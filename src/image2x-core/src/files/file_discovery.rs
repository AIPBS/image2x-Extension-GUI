//! Discovery and classification of files supplied to the queue.

use std::collections::HashSet;
use std::fs;
use std::io;
use std::path::Path;
use std::time::{Duration, Instant};

use crate::ipc::frame_cancel::Cancellation;
use serde::{Deserialize, Serialize};

#[derive(Debug, Deserialize)]
pub struct DiscoveryRequest {
    #[serde(default)]
    pub path: String,
    #[serde(default)]
    pub paths: Vec<String>,
    pub recursive: bool,
    pub image_extensions: String,
    pub video_extensions: String,
    #[serde(default)]
    pub existing_paths: Vec<String>,
}

#[derive(Debug, Serialize)]
pub struct DiscoveredFile {
    pub name: String,
    pub path: String,
    pub kind: &'static str,
    pub duplicate: bool,
    pub insert: bool,
}

#[derive(Debug, Serialize)]
pub struct DiscoveryResult {
    pub files: Vec<DiscoveredFile>,
    pub skipped_non_utf8: usize,
    pub failures: Vec<DiscoveryFailure>,
    pub complete: bool,
}

#[derive(Debug, Serialize)]
pub struct DiscoveryFailure {
    pub path: String,
    pub message: String,
}

pub(crate) fn discover(
    request: &DiscoveryRequest,
    cancellation: &Cancellation,
) -> io::Result<DiscoveryResult> {
    let images = extensions(&request.image_extensions);
    let videos = extensions(&request.video_extensions);
    let mut files = Vec::new();
    let mut ancestors = HashSet::new();
    let mut seen: HashSet<String> = request.existing_paths.iter().cloned().collect();
    let mut skipped = 0;
    let mut failures = Vec::new();
    let paths = if request.paths.is_empty() {
        std::slice::from_ref(&request.path)
    } else {
        &request.paths
    };
    for path in paths {
        let result = visit(
            Path::new(path),
            request.recursive,
            (&images, &videos),
            &mut ancestors,
            (&mut files, &mut seen),
            (&mut skipped, cancellation),
            true,
        );
        if cancellation.is_cancelled() {
            return Err(io::Error::new(
                io::ErrorKind::Interrupted,
                "file discovery cancelled",
            ));
        }
        if let Err(error) = result {
            failures.push(DiscoveryFailure {
                path: path.clone(),
                message: error.to_string(),
            });
        }
        ancestors.clear();
    }
    Ok(DiscoveryResult {
        files,
        skipped_non_utf8: skipped,
        complete: failures.is_empty(),
        failures,
    })
}

fn extensions(value: &str) -> HashSet<String> {
    value.split(':').map(str::to_lowercase).collect()
}

fn image_extension(extension: &str, images: &HashSet<String>) -> bool {
    extension == "gif" || extension == "apng" || images.contains(extension)
}

/// Choose the dimension probe using the same extension rules as discovery.
pub(crate) fn dimension_probe(path: &str, image_extensions: &str) -> &'static str {
    let extension = Path::new(path)
        .extension()
        .unwrap_or_default()
        .to_str()
        .unwrap_or_default()
        .to_lowercase();
    if image_extension(&extension, &extensions(image_extensions)) {
        "image"
    } else {
        "video"
    }
}

/// Lists visible writable entries after the directory contents stop changing.
pub fn list_directory(path: &str) -> io::Result<Vec<String>> {
    let path = if path.is_empty() { "." } else { path };
    let mut previous = Vec::new();
    let deadline = Instant::now() + Duration::from_secs(110);
    loop {
        let mut names = Vec::new();
        for entry in fs::read_dir(path)? {
            let entry = entry?;
            let name = entry.file_name().into_string().map_err(|_| {
                io::Error::new(io::ErrorKind::InvalidData, "file name is not valid Unicode")
            })?;
            let metadata = match fs::metadata(entry.path()) {
                Ok(metadata) => metadata,
                Err(error) if error.kind() == io::ErrorKind::NotFound => continue,
                Err(error) => return Err(error),
            };
            if name.starts_with('.') || is_hidden(&metadata) {
                continue;
            }
            if metadata.is_file() && !metadata.permissions().readonly() {
                names.push(name);
            }
        }
        names.sort_by(|a, b| a.encode_utf16().cmp(b.encode_utf16()));
        if names == previous {
            return Ok(names);
        }
        if Instant::now() >= deadline {
            return Err(io::Error::new(
                io::ErrorKind::TimedOut,
                "directory contents did not settle",
            ));
        }
        previous = names;
        // This request owns the scan until it settles or its deadline expires.
        std::thread::sleep(Duration::from_millis(100));
    }
}

fn visit(
    path: &Path,
    recursive: bool,
    extensions: (&HashSet<String>, &HashSet<String>),
    ancestors: &mut HashSet<std::path::PathBuf>,
    tracking: (&mut Vec<DiscoveredFile>, &mut HashSet<String>),
    state: (&mut usize, &Cancellation),
    root: bool,
) -> io::Result<()> {
    if state.1.is_cancelled() {
        return Err(io::Error::new(
            io::ErrorKind::Interrupted,
            "file discovery cancelled",
        ));
    }
    let metadata = fs::metadata(path)?;
    if metadata.is_file() {
        if !root && metadata.permissions().readonly() {
            return Ok(());
        }
        let ext = path
            .extension()
            .unwrap_or_default()
            .to_str()
            .unwrap_or_default()
            .to_lowercase();
        let kind = if ext == "gif" || ext == "apng" {
            "gif"
        } else if image_extension(&ext, extensions.0) {
            "image"
        } else if extensions.1.contains(&ext) {
            "video"
        } else {
            return Ok(());
        };
        let Some(text) = path.to_str() else {
            *state.0 += 1;
            return Ok(());
        };
        let name = path
            .file_name()
            .unwrap_or_default()
            .to_str()
            .unwrap_or_default()
            .to_owned();
        let path = text.to_owned();
        #[cfg(windows)]
        let path = if root { path } else { path.replace('\\', "/") };
        let duplicate = !tracking.1.insert(path.clone());
        tracking.0.push(DiscoveredFile {
            name,
            path,
            kind,
            duplicate,
            insert: !duplicate,
        });
    } else if metadata.is_dir() {
        let canonical = fs::canonicalize(path)?;
        if !ancestors.insert(canonical.clone()) {
            return Ok(());
        }
        let mut entries = Vec::new();
        for entry in fs::read_dir(path)? {
            if state.1.is_cancelled() {
                return Err(io::Error::new(
                    io::ErrorKind::Interrupted,
                    "file discovery cancelled",
                ));
            }
            entries.push(entry?);
        }
        entries.sort_by_key(|entry| entry.file_name());
        for entry in entries {
            if state.1.is_cancelled() {
                return Err(io::Error::new(
                    io::ErrorKind::Interrupted,
                    "file discovery cancelled",
                ));
            }
            let entry_name = entry.file_name();
            if entry_name.as_encoded_bytes().starts_with(b".") {
                continue;
            }
            let entry_path = entry.path();
            let entry_metadata = match fs::metadata(&entry_path) {
                Ok(metadata) => metadata,
                Err(error) if error.kind() == io::ErrorKind::NotFound => continue,
                Err(error) => return Err(error),
            };
            if is_hidden(&entry_metadata) {
                continue;
            }
            if entry_metadata.is_file() && entry_metadata.permissions().readonly() {
                continue;
            }
            #[cfg(not(windows))]
            if entry_metadata.is_dir() && entry_metadata.permissions().readonly() {
                continue;
            }
            if entry_metadata.is_file() || (recursive && entry_metadata.is_dir()) {
                visit(
                    &entry_path,
                    recursive,
                    extensions,
                    ancestors,
                    (&mut *tracking.0, &mut *tracking.1),
                    (&mut *state.0, state.1),
                    false,
                )?;
            }
        }
        ancestors.remove(&canonical);
    }
    Ok(())
}

#[cfg(windows)]
fn is_hidden(metadata: &fs::Metadata) -> bool {
    use std::os::windows::fs::MetadataExt;
    metadata.file_attributes() & 0x2 != 0
}

#[cfg(not(windows))]
fn is_hidden(_: &fs::Metadata) -> bool {
    false
}
