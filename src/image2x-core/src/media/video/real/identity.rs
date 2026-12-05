//! Streaming source fingerprints for Real video cache identity.

use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct SourceStamp {
    device: u64,
    inode: u64,
    size: u64,
    modified: i64,
    modified_ns: i64,
    changed: i64,
    changed_ns: i64,
}

pub(crate) fn stamp(source: &Path) -> Result<SourceStamp, String> {
    use std::os::unix::fs::MetadataExt;
    let metadata = std::fs::metadata(source).map_err(|e| format!("video source metadata: {e}"))?;
    if !metadata.is_file() {
        return Err("video source is not a regular file".into());
    }
    Ok(SourceStamp {
        device: metadata.dev(),
        inode: metadata.ino(),
        size: metadata.len(),
        modified: metadata.mtime(),
        modified_ns: metadata.mtime_nsec(),
        changed: metadata.ctime(),
        changed_ns: metadata.ctime_nsec(),
    })
}

/// The supervisor owns and reaps the checksum process and its pipes before
/// returning; the checksum utility streams the file rather than buffering it.
fn readable(source: &Path, deadline: Instant, cancel: &Cancellation) -> Result<(), String> {
    let mut file = std::fs::File::open(source).map_err(|e| format!("video source read: {e}"))?;
    let mut bytes = [0; 65536];
    loop {
        if cancel.is_cancelled() {
            return Err("video fingerprint cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("video fingerprint timed out".into());
        }
        match file.read(&mut bytes) {
            Ok(0) => return Ok(()),
            Ok(_) => {}
            Err(error) if error.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(format!("video source read: {error}")),
        }
    }
}

pub(crate) fn digest(
    source: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Option<String>, String> {
    let path = source.to_str().ok_or("video source path is not UTF-8")?;
    let directory = source.parent().ok_or("video source directory is missing")?;
    let result = crate::engines::frame::pass::process::run_generic(
        Path::new("sha256sum"),
        &["--zero".into(), "--".into(), path.into()],
        directory,
        deadline,
        cancel,
        false,
    );
    if cancel.is_cancelled() {
        return Err("video fingerprint cancelled".into());
    }
    if result.timed_out || Instant::now() >= deadline {
        return Err("video fingerprint timed out".into());
    }
    if result.started && !result.finished {
        return Err(format!(
            "video fingerprint process cleanup unconfirmed: {}",
            result.diagnostic
        ));
    }
    if !result.started || result.exit_code != Some(0) || !result.diagnostic.is_empty() {
        readable(source, deadline, cancel)?;
        return Ok(None);
    }
    let bytes = result.stdout.as_bytes();
    if bytes.len() != 67 + path.len()
        || bytes[64] != b' '
        || !matches!(bytes[65], b' ' | b'*')
        || bytes.last() != Some(&0)
        || &bytes[66..bytes.len() - 1] != path.as_bytes()
        || !bytes[..64].iter().all(u8::is_ascii_hexdigit)
    {
        readable(source, deadline, cancel)?;
        return Ok(None);
    }
    Ok(Some(result.stdout[..64].to_ascii_lowercase()))
}

pub(crate) fn snapshot(
    source: &Path,
    workspace: &Path,
    original: SourceStamp,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<PathBuf, String> {
    check_stamp(source, original, cancel)?;
    let mut path = workspace.join("source-snapshot");
    if let Some(extension) = source.extension() {
        path.set_extension(extension);
    }
    let mut input = std::fs::File::open(source).map_err(|e| format!("video source read: {e}"))?;
    let mut output = std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&path)
        .map_err(|e| format!("video snapshot reservation: {e}"))?;
    let mut buffer = [0; 65536];
    loop {
        if cancel.is_cancelled() {
            return Err("video snapshot cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("video snapshot timed out".into());
        }
        let count = match input.read(&mut buffer) {
            Ok(count) => count,
            Err(error) if error.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(format!("video source read: {error}")),
        };
        if count == 0 {
            break;
        }
        output
            .write_all(&buffer[..count])
            .map_err(|e| format!("video snapshot write: {e}"))?;
    }
    output
        .sync_all()
        .map_err(|e| format!("video snapshot sync: {e}"))?;
    check_stamp(source, original, cancel)?;
    Ok(path)
}

pub(crate) fn unchanged(
    source: &Path,
    snapshot: &Path,
    original: SourceStamp,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    if cancel.is_cancelled() {
        return Err("video fingerprint cancelled".into());
    }
    if stamp(source)? != original {
        return Err("video source changed during processing; output was not published".into());
    }
    let mut input = std::fs::File::open(source).map_err(|e| format!("video source read: {e}"))?;
    let mut stored =
        std::fs::File::open(snapshot).map_err(|e| format!("video snapshot read: {e}"))?;
    let mut left = [0; 65536];
    let mut right = [0; 65536];
    loop {
        if cancel.is_cancelled() {
            return Err("video fingerprint cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("video fingerprint timed out".into());
        }
        let count = match input.read(&mut left) {
            Ok(count) => count,
            Err(error) if error.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(format!("video source read: {error}")),
        };
        if let Err(error) = stored.read_exact(&mut right[..count]) {
            if error.kind() == std::io::ErrorKind::UnexpectedEof {
                return Err(
                    "video source changed during processing; output was not published".into(),
                );
            }
            return Err(format!("video snapshot read: {error}"));
        }
        if left[..count] != right[..count] {
            return Err("video source changed during processing; output was not published".into());
        }
        if count == 0 {
            if stored
                .read(&mut right[..1])
                .map_err(|e| format!("video snapshot read: {e}"))?
                != 0
            {
                return Err(
                    "video source changed during processing; output was not published".into(),
                );
            }
            break;
        }
    }
    if cancel.is_cancelled() {
        return Err("video fingerprint cancelled".into());
    }
    if stamp(source)? != original {
        return Err("video source changed during processing; output was not published".into());
    }
    Ok(())
}

pub(crate) fn check_stamp(
    source: &Path,
    original: SourceStamp,
    cancel: &Cancellation,
) -> Result<(), String> {
    if cancel.is_cancelled() {
        return Err("video processing cancelled".into());
    }
    if stamp(source)? != original {
        return Err("video source changed during processing; output was not published".into());
    }
    Ok(())
}

pub(crate) fn compare_current(
    source: &Path,
    snapshot: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    if cancel.is_cancelled() {
        return Err("video processing cancelled".into());
    }
    let original = stamp(source)?;
    unchanged(source, snapshot, original, deadline, cancel)
}

pub(crate) fn cache_identity(
    job: &crate::media::video::real::segment::Job<'_>,
) -> Result<String, String> {
    let metadata =
        std::fs::metadata(job.source).map_err(|e| format!("video source identity: {e}"))?;
    let modified = metadata
        .modified()
        .map_err(|e| format!("video source identity: {e}"))?
        .duration_since(std::time::UNIX_EPOCH)
        .map_err(|e| format!("video source identity: {e}"))?;
    Ok(format!(
        "{}:{}:{}:{}:{:?}:{:?}",
        job.cache_identity,
        job.source.display(),
        metadata.len(),
        modified.as_nanos(),
        job.source_stamp,
        job.request
    ))
}

pub(crate) fn mark_untrusted(root: &Path) -> Result<(), String> {
    let marker = root.join(".image2x-untrusted");
    match std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&marker)
    {
        Ok(file) => file
            .sync_all()
            .map_err(|e| format!("video cache invalidation: {e}"))?,
        Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {
            if !std::fs::symlink_metadata(&marker)
                .map_err(|e| format!("video cache invalidation: {e}"))?
                .file_type()
                .is_file()
            {
                return Err("video cache invalidation marker is not a regular file".into());
            }
        }
        Err(error) => return Err(format!("video cache invalidation: {error}")),
    }
    std::fs::File::open(root)
        .and_then(|dir| dir.sync_all())
        .map_err(|e| format!("video cache invalidation sync: {e}"))
}

pub(crate) fn retain_failed(
    error: String,
    config: &Path,
    legacy: &Path,
    source: &Path,
    original: SourceStamp,
    fingerprinted: bool,
    reservation: &mut crate::media::video::real::workspace::reserve::Lease,
) -> String {
    reservation.retain_if_unconfirmed(&error);
    let safe = fingerprinted
        && !error.contains("video source changed")
        && !error.contains("cleanup unconfirmed")
        && !error.contains("process group cleanup failed")
        && !error.contains("child cleanup failed")
        && !error.contains("process observation failed")
        && !error.contains("pipe read failed")
        && !error.contains("pipe reader failed")
        && !error.contains("pipe reader startup failed")
        && stamp(source).is_ok_and(|current| current == original);
    if !safe {
        let invalidation = config
            .parent()
            .ok_or("video cache directory missing".to_owned())
            .and_then(mark_untrusted);
        if let Err(invalidation) = invalidation {
            reservation.retain();
            return format!(
                "{error}; {invalidation}; video cache reservation retained at {}",
                config.display()
            );
        }
    }
    format!(
        "{error}; persistent checkpoint at {}; legacy cache retained at {}",
        config.display(),
        legacy.display()
    )
}
