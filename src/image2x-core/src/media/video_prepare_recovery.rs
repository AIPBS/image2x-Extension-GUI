//! Preserve incomplete owned preparation artifacts before retrying.

use std::fs;
use std::path::{Path, PathBuf};

pub(crate) fn present(path: &Path) -> Result<bool, String> {
    match fs::symlink_metadata(path) {
        Ok(_) => Ok(true),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(false),
        Err(error) => Err(format!("video cache inspection: {error}")),
    }
}

pub(crate) fn preserve(root: &Path, paths: &[&Path]) -> Result<Option<PathBuf>, String> {
    let mut retained = Vec::new();
    for path in paths {
        if path.parent() != Some(root) {
            return Err("video recovery path is outside its workspace".into());
        }
        if present(path)? {
            retained.push(*path);
        }
    }
    if retained.is_empty() {
        return Ok(None);
    }
    for number in 0..128 {
        let directory = root.join(format!(".image2x-recovery-{number}"));
        match fs::create_dir(&directory) {
            Ok(()) => {
                for path in retained {
                    let name = path.file_name().ok_or("invalid video recovery path")?;
                    fs::rename(path, directory.join(name)).map_err(|error| {
                        format!(
                            "video recovery retained at {}: {error}",
                            directory.display()
                        )
                    })?;
                }
                return Ok(Some(directory));
            }
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("video recovery reservation: {error}")),
        }
    }
    Err("unable to reserve video recovery directory".into())
}
