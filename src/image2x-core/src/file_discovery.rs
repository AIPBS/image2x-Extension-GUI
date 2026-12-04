//! Discovery and classification of files supplied to the queue.

use std::collections::HashSet;
use std::fs;
use std::io;
use std::path::Path;
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};

#[derive(Debug, Deserialize)]
pub struct DiscoveryRequest {
    pub path: String,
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
}

pub fn discover(request: &DiscoveryRequest) -> io::Result<Vec<DiscoveredFile>> {
    let images = extensions(&request.image_extensions);
    let videos = extensions(&request.video_extensions);
    let mut files = Vec::new();
    let mut ancestors = HashSet::new();
    let mut seen: HashSet<String> = request.existing_paths.iter().cloned().collect();
    visit(
        Path::new(&request.path),
        request.recursive,
        (&images, &videos),
        &mut ancestors,
        &mut files,
        &mut seen,
        true,
    )?;
    Ok(files)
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
        .to_string_lossy()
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
    files: &mut Vec<DiscoveredFile>,
    seen: &mut HashSet<String>,
    root: bool,
) -> io::Result<()> {
    let metadata = fs::metadata(path)?;
    if metadata.is_file() {
        if !root && metadata.permissions().readonly() {
            return Ok(());
        }
        let ext = path
            .extension()
            .unwrap_or_default()
            .to_string_lossy()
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
        let name = path
            .file_name()
            .unwrap_or_default()
            .to_string_lossy()
            .into_owned();
        let path = path.to_string_lossy().into_owned();
        #[cfg(windows)]
        let path = if root { path } else { path.replace('\\', "/") };
        let duplicate = !seen.insert(path.clone());
        files.push(DiscoveredFile {
            name,
            path,
            kind,
            duplicate,
        });
    } else if metadata.is_dir() {
        let canonical = fs::canonicalize(path)?;
        if !ancestors.insert(canonical.clone()) {
            return Ok(());
        }
        let mut entries = fs::read_dir(path)?.collect::<io::Result<Vec<_>>>()?;
        entries.sort_by_key(|entry| entry.file_name());
        for entry in entries {
            let entry_path = entry.path();
            let entry_metadata = match fs::metadata(&entry_path) {
                Ok(metadata) => metadata,
                Err(error) if error.kind() == io::ErrorKind::NotFound => continue,
                Err(error) => return Err(error),
            };
            if entry.file_name().to_string_lossy().starts_with('.') || is_hidden(&entry_metadata) {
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
                    files,
                    seen,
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
