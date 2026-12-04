//! Filesystem operations requested by the presentation layer.

use std::fs::{self, OpenOptions};
use std::io::{self, Write};
#[cfg(unix)]
use std::os::unix::fs::OpenOptionsExt;
use std::path::Path;
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Debug, Deserialize)]
#[serde(tag = "operation", rename_all = "snake_case")]
pub enum FileOperation {
    MakeDirectory {
        path: String,
    },
    ReserveDirectory {
        path: String,
    },
    SettingsPath {
        directory: String,
        fallback: String,
    },
    RemoveDirectory {
        path: String,
    },
    WriteMarker {
        path: String,
        message: String,
    },
    DirectoryWritable {
        path: String,
    },
    SourceDirectoryWritable {
        path: String,
    },
    ImageNames {
        path: String,
        source: String,
        scale: i32,
        denoise: i32,
        width: Option<i32>,
        height: Option<i32>,
    },
    PreprocessNames {
        path: String,
    },
    ConversionName {
        original: String,
        scaled: String,
        format: String,
        quality: i32,
        dimensions: String,
        denoise: Option<i32>,
    },
    DirectoryEmpty {
        path: String,
    },
    DirectoryExists {
        path: String,
    },
    ProgressFileCount {
        path: String,
    },
    ListDirectory {
        path: String,
    },
    Trash {
        path: String,
    },
    Persist {
        path: String,
        source: String,
    },
    FinishAction {
        program: String,
        action: String,
    },
}

pub fn execute(operation: &FileOperation) -> io::Result<Value> {
    match operation {
        FileOperation::MakeDirectory { path } => {
            let path = checked_path(path)?;
            match fs::create_dir(path) {
                Ok(()) => {}
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists && path.is_dir() => {}
                Err(error) => return Err(error),
            }
        }
        FileOperation::ReserveDirectory { path } => {
            fs::create_dir(checked_path(path)?)?;
        }
        FileOperation::SettingsPath {
            directory,
            fallback,
        } => {
            let fallback = checked_path(fallback)?;
            let selected = if !directory.is_empty() && fs::create_dir_all(directory).is_ok() {
                Path::new(directory).join("settings.ini")
            } else {
                fallback.to_path_buf()
            };
            return Ok(json!({"path": selected.to_string_lossy()}));
        }
        FileOperation::RemoveDirectory { path } => {
            let path = checked_path(path)?;
            match fs::remove_dir_all(path) {
                Ok(()) => {}
                Err(error) if error.kind() == io::ErrorKind::NotFound => {}
                Err(error) => return Err(error),
            }
        }
        FileOperation::WriteMarker { path, message } => {
            let message = if message.trim().is_empty() {
                "Waifu2x-Extension-GUI\nDo NOT delete this file!!"
            } else {
                message
            };
            fs::write(checked_path(path)?, message)?;
        }
        FileOperation::DirectoryWritable { path } => {
            check_writable(checked_path(path)?)?;
        }
        FileOperation::SourceDirectoryWritable { path } => {
            let folder = crate::file_naming::folder(path)?;
            check_writable(checked_path(&folder)?)?;
        }
        FileOperation::ImageNames {
            path,
            source,
            scale,
            denoise,
            width,
            height,
        } => {
            let custom = match (width, height) {
                (None, None) => None,
                (Some(width), Some(height)) => Some((*width, *height)),
                _ => {
                    return Err(io::Error::new(
                        io::ErrorKind::InvalidInput,
                        "incomplete image dimensions",
                    ))
                }
            };
            return crate::file_naming::image_names(path, source, *scale, *denoise, custom);
        }
        FileOperation::PreprocessNames { path } => {
            return crate::file_naming::preprocess_names(path);
        }
        FileOperation::ConversionName {
            original,
            scaled,
            format,
            quality,
            dimensions,
            denoise,
        } => {
            return crate::file_naming::conversion_name(
                original, scaled, format, *quality, dimensions, *denoise,
            );
        }
        FileOperation::DirectoryEmpty { path } => {
            let mut entries = fs::read_dir(checked_path(path)?)?;
            let empty = loop {
                match entries.next() {
                    Some(Ok(entry)) if entry.file_name().to_string_lossy().starts_with('.') => {}
                    Some(Ok(_)) => break false,
                    Some(Err(error)) => return Err(error),
                    None => break true,
                }
            };
            return Ok(json!({"empty": empty}));
        }
        FileOperation::DirectoryExists { path } => {
            let path = path.trim();
            let path = if path.is_empty() { "." } else { path };
            let exists = match fs::metadata(path) {
                Ok(metadata) => metadata.is_dir(),
                Err(error)
                    if matches!(
                        error.kind(),
                        io::ErrorKind::NotFound | io::ErrorKind::NotADirectory
                    ) =>
                {
                    false
                }
                Err(error) => return Err(error),
            };
            return Ok(json!({"exists": exists}));
        }
        FileOperation::ProgressFileCount { path } => {
            let path = checked_path(path)?;
            let deadline = Instant::now() + Duration::from_secs(2);
            let mut previous = Vec::new();
            loop {
                let mut names = Vec::new();
                for entry in fs::read_dir(path)? {
                    let entry = entry?;
                    let name = entry.file_name();
                    if name.to_string_lossy().starts_with('.') {
                        continue;
                    }
                    let metadata = match fs::metadata(entry.path()) {
                        Ok(metadata) => metadata,
                        Err(error) if error.kind() == io::ErrorKind::NotFound => continue,
                        Err(error) => return Err(error),
                    };
                    if !metadata.is_file() || metadata.permissions().readonly() {
                        continue;
                    }
                    #[cfg(windows)]
                    {
                        use std::os::windows::fs::MetadataExt;
                        if metadata.file_attributes() & 2 != 0 {
                            continue;
                        }
                    }
                    names.push(name);
                }
                names.sort_unstable();
                if names == previous || Instant::now() >= deadline {
                    let count = i32::try_from(names.len())
                        .map_err(|_| io::Error::other("file count exceeds display range"))?;
                    return Ok(json!({"count": count}));
                }
                previous = names;
                // The request owns this scan until it settles or the deadline expires.
                std::thread::sleep(Duration::from_millis(100));
            }
        }
        FileOperation::ListDirectory { path } => {
            return Ok(json!({"names": crate::file_discovery::list_directory(path)?}));
        }
        FileOperation::Trash { path } => {
            let path = checked_path(path)?;
            if !path.exists() {
                return Ok(json!({}));
            }
            #[cfg(windows)]
            crate::file_trash_windows::trash(path)?;
            #[cfg(target_os = "macos")]
            {
                // The script is fixed; the path is a separate argv item, not script text.
                // The request waits for Finder to finish before reporting success.
                let status = Command::new("/usr/bin/osascript")
                    .arg("-e")
                    .arg("on run argv\n set targetFile to POSIX file (item 1 of argv) as alias\n tell application \"Finder\" to delete targetFile\nend run")
                    .arg(std::path::absolute(path)?)
                    .status()?;
                if !status.success() {
                    return Err(io::Error::other(format!("Finder trash failed: {status}")));
                }
            }
            #[cfg(all(not(windows), not(target_os = "macos")))]
            {
                // Wait for gio to finish before reporting that the file was trashed.
                let status = Command::new("gio")
                    .arg("trash")
                    .arg("--")
                    .arg(path)
                    .status()?;
                if !status.success() {
                    return Err(io::Error::other(format!("gio trash failed: {status}")));
                }
            }
        }
        FileOperation::Persist { path, source } => {
            persist(checked_path(path)?, checked_path(source)?)?;
        }
        FileOperation::FinishAction { program, action } => {
            if action != "standby" && action != "hibernate" {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "invalid finish action",
                ));
            }
            // The request owns the helper until it exits, including a failed exit.
            let status = Command::new(checked_path(program)?).arg(action).status()?;
            if !status.success() {
                return Err(io::Error::other(format!("finish action failed: {status}")));
            }
        }
    }
    Ok(json!({}))
}

pub(crate) fn persist(destination: &Path, source: &Path) -> io::Result<()> {
    persist_from(destination, &mut fs::File::open(source)?)
}

pub(crate) fn persist_bytes(destination: &Path, bytes: &[u8]) -> io::Result<()> {
    persist_from(destination, &mut io::Cursor::new(bytes))
}

fn persist_from(destination: &Path, source: &mut impl io::Read) -> io::Result<()> {
    // Each writer owns its temporary file until rename; concurrent saves are last-writer-wins.
    static NEXT: AtomicU64 = AtomicU64::new(0);
    let parent = destination
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    for _ in 0..32 {
        let temp = parent.join(format!(
            ".image2x-save-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        let mut options = OpenOptions::new();
        options.write(true).create_new(true);
        #[cfg(unix)]
        options.mode(0o600);
        let mut output = match options.open(&temp) {
            Ok(file) => file,
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        };
        let result = (|| {
            io::copy(source, &mut output)?;
            if let Ok(metadata) = fs::metadata(destination) {
                output.set_permissions(metadata.permissions())?;
            }
            output.sync_all()?;
            drop(output);
            fs::rename(&temp, destination)
        })();
        if result.is_err() {
            let _ = fs::remove_file(&temp);
        }
        return result;
    }
    Err(io::Error::new(
        io::ErrorKind::AlreadyExists,
        "unable to reserve save file",
    ))
}

fn checked_path(path: &str) -> io::Result<&Path> {
    if path.is_empty() {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "empty path"));
    }
    Ok(Path::new(path))
}

pub(crate) fn check_writable(path: &Path) -> io::Result<()> {
    static NEXT: AtomicU64 = AtomicU64::new(0);
    for _ in 0..32 {
        let name = format!(
            ".image2x-write-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        );
        let probe = path.join(name);
        match OpenOptions::new().write(true).create_new(true).open(&probe) {
            Ok(mut file) => {
                let result = file.write_all(b"image2x");
                drop(file);
                let cleanup = fs::remove_file(probe);
                result?;
                return cleanup;
            }
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        }
    }
    Err(io::Error::new(
        io::ErrorKind::AlreadyExists,
        "unable to reserve writable probe",
    ))
}
