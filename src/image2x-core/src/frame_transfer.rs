//! Staged frame replacement, retaining recovery copies on failure.

use std::collections::HashSet;
use std::fs;
use std::io::{self, ErrorKind};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT: AtomicU64 = AtomicU64::new(0);

struct Staged {
    source: PathBuf,
    target: PathBuf,
    replacement: PathBuf,
    backup: Option<PathBuf>,
}

pub(crate) fn replace(destination: &Path, moves: &[(PathBuf, PathBuf)]) -> io::Result<()> {
    let mut targets = HashSet::new();
    for (source, target) in moves {
        if !targets.insert(target.clone()) || source == target {
            return Err(io::Error::new(
                ErrorKind::InvalidInput,
                "overlapping frame targets",
            ));
        }
    }
    let directory = reserve(destination)?;
    let mut staged = Vec::with_capacity(moves.len());
    let preparation = (|| {
        for (index, (source, target)) in moves.iter().enumerate() {
            let replacement = directory.join(format!("new-{index}"));
            fs::copy(source, &replacement)?;
            let backup = match fs::symlink_metadata(target) {
                Ok(metadata) if metadata.file_type().is_file() => {
                    let backup = directory.join(format!("old-{index}"));
                    fs::copy(target, &backup)?;
                    Some(backup)
                }
                Ok(_) => {
                    return Err(io::Error::new(
                        ErrorKind::InvalidInput,
                        "frame target is not a regular file",
                    ))
                }
                Err(error) if error.kind() == ErrorKind::NotFound => None,
                Err(error) => return Err(error),
            };
            staged.push(Staged {
                source: source.clone(),
                target: target.clone(),
                replacement,
                backup,
            });
        }
        Ok(())
    })();
    if let Err(error) = preparation {
        let _ = fs::remove_dir_all(&directory);
        return Err(error);
    }
    let manifest = staged
        .iter()
        .map(|item| {
            serde_json::json!({
                "source": item.source,
                "target": item.target,
                "replacement": item.replacement,
                "backup": item.backup,
            })
        })
        .collect::<Vec<_>>();
    let manifest_path = directory.join("manifest.json");
    let manifest_bytes = match serde_json::to_vec(&manifest) {
        Ok(bytes) => bytes,
        Err(error) => {
            let _ = fs::remove_dir_all(&directory);
            return Err(io::Error::other(error));
        }
    };
    if let Err(error) = fs::write(&manifest_path, manifest_bytes)
        .and_then(|_| fs::File::open(&manifest_path)?.sync_all())
    {
        let _ = fs::remove_dir_all(&directory);
        return Err(error);
    }
    for (index, item) in staged.iter().enumerate() {
        if let Err(error) = fs::rename(&item.replacement, &item.target) {
            let mut rollback_error = None;
            for previous in staged[..index].iter().rev() {
                let result = match &previous.backup {
                    Some(backup) => fs::rename(backup, &previous.target),
                    None => fs::remove_file(&previous.target),
                };
                if let Err(failure) = result {
                    rollback_error = Some(failure);
                }
            }
            if let Some(failure) = rollback_error {
                return Err(io::Error::other(format!("frame transfer failed: {error}; rollback failed: {failure}; recovery files: {}", directory.display())));
            }
            let _ = fs::remove_dir_all(&directory);
            return Err(error);
        }
    }
    for item in &staged {
        if let Err(error) = fs::remove_file(&item.source) {
            return Err(io::Error::other(format!(
                "frame transfer committed but source cleanup failed: {error}; recovery files: {}",
                directory.display()
            )));
        }
    }
    fs::remove_dir_all(directory)
}

fn reserve(destination: &Path) -> io::Result<PathBuf> {
    for _ in 0..32 {
        let path = destination.join(format!(
            ".image2x-frames-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        match fs::create_dir(&path) {
            Ok(()) => return Ok(path),
            Err(error) if error.kind() == ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        }
    }
    Err(io::Error::new(
        ErrorKind::AlreadyExists,
        "unable to reserve frame staging directory",
    ))
}
