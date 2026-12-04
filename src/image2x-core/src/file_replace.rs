//! Publish replacement output while keeping recoverable originals.
use std::fs;
use std::io::{self, ErrorKind};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT: AtomicU64 = AtomicU64::new(0);

pub fn replace(original: &str, output: &str, target: &str, trash: bool) -> io::Result<PathBuf> {
    if original.is_empty() || output.is_empty() || target.is_empty() {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "empty replacement path",
        ));
    }
    let original = Path::new(original);
    let original_requested = original.to_path_buf();
    let output = Path::new(output);
    let target = Path::new(target);
    crate::file_delete::validate(original, output)?;
    if !fs::symlink_metadata(original)?.file_type().is_file()
        || !fs::symlink_metadata(output)?.file_type().is_file()
    {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "replacement requires regular files",
        ));
    }
    if !fs::metadata(original)?.is_file() || !fs::metadata(output)?.is_file() {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "replacement paths must be files",
        ));
    }
    let original = fs::canonicalize(original)?;
    let output = fs::canonicalize(output)?;
    let parent = target
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let target =
        fs::canonicalize(parent)?.join(target.file_name().ok_or_else(|| {
            io::Error::new(ErrorKind::InvalidInput, "invalid replacement target")
        })?);
    if original == output || target == output {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "output aliases original or destination",
        ));
    }
    let backup_target = target != original && target.try_exists()?;
    if backup_target && !fs::symlink_metadata(&target)?.file_type().is_file() {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "replacement destination is not a regular file",
        ));
    }
    if trash {
        return replace_with_trash(
            &original_requested,
            &original,
            &output,
            &target,
            backup_target,
        );
    }
    let staging = reserve(parent)?;
    let staged = staging.join("output");
    if let Err(error) = fs::copy(&output, &staged).and_then(|_| fs::File::open(&staged)?.sync_all())
    {
        let _ = fs::remove_file(&staged);
        let _ = fs::remove_dir(&staging);
        return Err(error);
    }
    let original_backup = staging.join("original");
    if let Err(error) = fs::rename(&original, &original_backup) {
        let _ = fs::remove_file(&staged);
        let _ = fs::remove_dir(&staging);
        return Err(error);
    }
    if let Err(error) = sync_directory(&staging).and_then(|()| sync_directory(parent)) {
        return rollback(error, &staging, &original, &original_backup, None);
    }
    let target_backup = staging.join("target");
    if backup_target {
        match fs::symlink_metadata(&target) {
            Ok(metadata) if metadata.file_type().is_file() => {}
            Ok(_) => {
                return rollback(
                    io::Error::new(ErrorKind::InvalidInput, "replacement destination changed"),
                    &staging,
                    &original,
                    &original_backup,
                    None,
                )
            }
            Err(error) => return rollback(error, &staging, &original, &original_backup, None),
        };
        if let Err(error) = fs::rename(&target, &target_backup) {
            return rollback(error, &staging, &original, &original_backup, None);
        }
        if let Err(error) = sync_directory(&staging).and_then(|()| sync_directory(parent)) {
            return rollback(
                error,
                &staging,
                &original,
                &original_backup,
                Some((&target, &target_backup)),
            );
        }
    }
    if let Err(error) = fs::hard_link(&staged, &target) {
        return rollback(
            error,
            &staging,
            &original,
            &original_backup,
            backup_target.then_some((&target, &target_backup)),
        );
    }
    if let Err(error) = sync_directory(parent) {
        return Err(io::Error::other(format!(
            "output publication could not be synced; recovery retained at {}: {error}",
            staging.display()
        )));
    }
    if let Err(error) = fs::remove_file(&staged) {
        return Err(io::Error::other(format!(
            "output published; original backup retained at {}: {error}",
            original_backup.display()
        )));
    }
    if let Err(error) = fs::remove_file(&output) {
        return Err(io::Error::other(format!(
            "output published; original backup retained at {}: {error}",
            original_backup.display()
        )));
    }
    Ok(staging)
}

fn replace_with_trash(
    original_requested: &Path,
    original: &Path,
    output: &Path,
    target: &Path,
    backup_target: bool,
) -> io::Result<PathBuf> {
    if !fs::symlink_metadata(original_requested)?
        .file_type()
        .is_file()
    {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "recycle requires a regular original file",
        ));
    }
    let staging = reserve(
        target
            .parent()
            .ok_or_else(|| io::Error::new(ErrorKind::InvalidInput, "missing target directory"))?,
    )?;
    let staged = staging.join("output");
    let original_backup = staging.join("original");
    let target_backup = staging.join("target");
    let prepare = || -> io::Result<()> {
        fs::copy(output, &staged)?;
        fs::File::open(&staged)?.sync_all()?;
        fs::copy(original, &original_backup)?;
        fs::File::open(&original_backup)?.sync_all()?;
        if backup_target {
            fs::copy(target, &target_backup)?;
            fs::File::open(&target_backup)?.sync_all()?;
        }
        sync_directory(&staging)?;
        Ok(())
    };
    if let Err(error) = prepare() {
        if let Err(cleanup) = cleanup_copies(&staging) {
            return Err(io::Error::other(format!("{error}; {cleanup}")));
        }
        return Err(error);
    }
    let trash_file = |path: &Path| -> io::Result<()> {
        let path = path
            .to_str()
            .ok_or_else(|| io::Error::new(ErrorKind::InvalidInput, "invalid recycle path"))?;
        crate::file_service::execute(&crate::file_service::FileOperation::Trash {
            path: path.to_owned(),
        })
        .map(|_| ())
    };
    if let Err(error) = trash_file(original_requested) {
        return restore_copies(
            io::Error::other(format!("recycle outcome is unconfirmed: {error}")),
            &staging,
            original_requested,
            &original_backup,
            None,
        );
    }
    if backup_target {
        match fs::symlink_metadata(target) {
            Ok(metadata) if metadata.file_type().is_file() => {}
            Ok(_) => {
                return restore_copies(
                    io::Error::new(ErrorKind::InvalidInput, "replacement destination changed"),
                    &staging,
                    original_requested,
                    &original_backup,
                    None,
                )
            }
            Err(error) => {
                return restore_copies(error, &staging, original_requested, &original_backup, None)
            }
        };
        if let Err(error) = trash_file(target) {
            return restore_copies(
                error,
                &staging,
                original_requested,
                &original_backup,
                Some((target, &target_backup)),
            );
        }
    }
    if let Err(error) = fs::hard_link(&staged, target) {
        return restore_copies(
            error,
            &staging,
            original_requested,
            &original_backup,
            backup_target.then_some((target, target_backup.as_path())),
        );
    }
    if let Err(error) = sync_directory(target.parent().unwrap_or(Path::new("."))) {
        return Err(io::Error::other(format!(
            "output publication could not be synced; recovery retained at {}: {error}",
            staging.display()
        )));
