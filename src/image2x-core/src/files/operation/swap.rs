//! Replace frame directories while retaining the original on failure.

use std::fs;
use std::io::{self, ErrorKind};
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT: AtomicU64 = AtomicU64::new(0);

pub(crate) fn replace(source: &Path, destination: &Path) -> io::Result<()> {
    if !fs::symlink_metadata(source)?.file_type().is_dir()
        || !fs::symlink_metadata(destination)?.file_type().is_dir()
    {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "frame paths must be directories",
        ));
    }
    let source_real = fs::canonicalize(source)?;
    let destination_real = fs::canonicalize(destination)?;
    if source_real.starts_with(&destination_real) || destination_real.starts_with(&source_real) {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "frame directories overlap",
        ));
    }
    let parent = destination
        .parent()
        .filter(|path| !path.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    for _ in 0..32 {
        let staging = parent.join(format!(
            ".image2x-dir-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        match fs::create_dir(&staging) {
            Ok(()) => {}
            Err(error) if error.kind() == ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        }
        let backup = staging.join("original");
        if let Err(error) = fs::rename(destination, &backup) {
            let _ = fs::remove_dir(&staging);
            return Err(error);
        }
        if let Err(error) = fs::rename(source, destination) {
            if let Err(rollback) = fs::rename(&backup, destination) {
                return Err(io::Error::other(format!(
                    "frame replacement failed: {error}; restore failed: {rollback}; original: {}",
                    backup.display()
                )));
            }
            let _ = fs::remove_dir(&staging);
            return Err(error);
        }
        fs::remove_dir_all(&staging).map_err(|error| {
            io::Error::other(format!(
                "frame replacement completed but previous frames remain at {}: {error}",
                backup.display()
            ))
        })?;
        return Ok(());
    }
    Err(io::Error::new(
        ErrorKind::AlreadyExists,
        "unable to reserve frame backup",
    ))
}
