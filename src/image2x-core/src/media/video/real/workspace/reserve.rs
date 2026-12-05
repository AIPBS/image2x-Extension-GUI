//! In-process reservation for persistent video cache initialization and use.

use crate::ipc::cancel::frames::Cancellation;
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock};

static ACTIVE: OnceLock<Mutex<HashSet<PathBuf>>> = OnceLock::new();
static NEXT: AtomicU64 = AtomicU64::new(0);

pub(crate) fn prepare_frames(
    output: &Path,
    cancel: &Cancellation,
) -> Result<Option<PathBuf>, String> {
    // Serialize the recovery rename and directory reservation with Stop;
    // the registry lock is released before extraction starts.
    cancel.run_if_active(|| prepare_frames_active(output))
}

fn prepare_frames_active(output: &Path) -> Result<Option<PathBuf>, String> {
    let retained = match std::fs::symlink_metadata(output) {
        Ok(metadata)
            if metadata.file_type().is_dir()
                && std::fs::read_dir(output)
                    .map_err(|e| format!("video frame cache: {e}"))?
                    .next()
                    .is_none() =>
        {
            return Ok(None);
        }
        Ok(_) => Some(retain_directory(
            output,
            output.parent().ok_or("video cache parent missing")?,
        )?),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
        Err(error) => return Err(format!("video frame cache: {error}")),
    };
    std::fs::create_dir(output).map_err(|error| match &retained {
        Some(path) => format!(
            "video segment frames: {error}; prior data retained at {}",
            path.display()
        ),
        None => format!("video segment frames: {error}"),
    })?;
    Ok(retained)
}

pub(crate) fn cleanup_owned_cache(root: &Path) -> Result<bool, String> {
    let entries = std::fs::read_dir(root).map_err(|e| format!("video cache inspection: {e}"))?;
    for entry in entries {
        let entry = entry.map_err(|e| format!("video cache inspection: {e}"))?;
        let name = entry.file_name();
        let name = name.to_string_lossy();
        let kind = entry
            .file_type()
            .map_err(|e| format!("video cache inspection: {e}"))?;
        match name.as_ref() {
            "identity.json" | "video.ini" if kind.is_file() => {}
            ".image2x-video-active" if kind.is_dir() => {
                if std::fs::read_dir(entry.path())
                    .map_err(|e| format!("video cache inspection: {e}"))?
                    .next()
                    .is_some()
                {
                    return Ok(false);
                }
            }
            "frames" if kind.is_dir() => {
                if !owned_frames(&entry.path(), true)? {
                    return Ok(false);
                }
            }
            "clips" if kind.is_dir() => {
                if !owned_numbered(&entry.path(), "mp4")? {
                    return Ok(false);
                }
            }
            _ => return Ok(false),
        }
    }
    std::fs::remove_dir_all(root).map_err(|e| format!("video cache cleanup: {e}"))?;
    Ok(true)
}

fn owned_numbered(root: &Path, extension: &str) -> Result<bool, String> {
    for entry in std::fs::read_dir(root).map_err(|e| format!("video cache inspection: {e}"))? {
        let entry = entry.map_err(|e| format!("video cache inspection: {e}"))?;
        let name = entry.file_name().to_string_lossy().into_owned();
        if extension == "mp4" {
            if let Some(clip) = name.strip_suffix(".image2x-owned") {
                if !crate::media::video::real::workspace::clip::proven(&root.join(clip))? {
                    return Ok(false);
                }
                continue;
            }
        }
        let Some((number, suffix)) = name.rsplit_once('.') else {
            return Ok(false);
        };
        if !entry
            .file_type()
            .map_err(|e| format!("video cache inspection: {e}"))?
            .is_file()
            || suffix != extension
            || number.is_empty()
            || !number.bytes().all(|b| b.is_ascii_digit())
        {
            return Ok(false);
        }
        if extension == "mp4" && !crate::media::video::real::workspace::clip::proven(&entry.path())?
        {
            return Ok(false);
        }
    }
    Ok(true)
}

fn owned_frames(root: &Path, allow_scaled: bool) -> Result<bool, String> {
    for entry in std::fs::read_dir(root).map_err(|e| format!("video cache inspection: {e}"))? {
        let entry = entry.map_err(|e| format!("video cache inspection: {e}"))?;
        let kind = entry
            .file_type()
            .map_err(|e| format!("video cache inspection: {e}"))?;
        let name = entry.file_name().to_string_lossy().into_owned();
        if allow_scaled && name == "scaled" && kind.is_dir() {
            if !owned_frames(&entry.path(), false)? {
                return Ok(false);
            }
        } else {
            let Some(number) = name.strip_suffix(".png") else {
                return Ok(false);
            };
            if !kind.is_file() || number.is_empty() || !number.bytes().all(|b| b.is_ascii_digit()) {
                return Ok(false);
            }
        }
    }
    Ok(true)
}

pub(crate) fn retain_directory(source: &Path, parent: &Path) -> Result<PathBuf, String> {
    for _ in 0..128 {
        let path = parent.join(format!(
            ".image2x-video-recovery-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        let mut builder = std::fs::DirBuilder::new();
        {
            use std::os::unix::fs::DirBuilderExt;
            builder.mode(0o700);
        }
        match builder.create(&path) {
            Ok(()) => {
                let retained = path.join("data");
                std::fs::rename(source, &retained).map_err(|e| {
                    format!("video cache recovery retained at {}: {e}", path.display())
                })?;
                return Ok(retained);
            }
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("video cache recovery reservation: {error}")),
        }
    }
    Err("unable to reserve video cache recovery directory".into())
}

pub(crate) struct Lease {
    path: PathBuf,
    marker: PathBuf,
    retain: bool,
}

impl Lease {
    pub(crate) fn acquire(path: &Path) -> Result<Self, String> {
        let parent = std::fs::canonicalize(path.parent().ok_or("video cache parent missing")?)
            .map_err(|e| format!("video cache parent: {e}"))?;
        let path = parent.join(path.file_name().ok_or("video cache name missing")?);
        // The mutex protects reservations only; the lease, not the lock,
        // survives media processes and checkpoint writes.
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "video cache reservation is poisoned")?;
        if !active.insert(path.clone()) {
            return Err("video cache is already in use".into());
        }
        let marker = parent.join(".image2x-video-active");
        if let Err(error) = std::fs::create_dir(&marker) {
            active.remove(&path);
            return Err(format!(
                "video cache is active or needs recovery at {}: {error}",
                marker.display()
            ));
        }
        Ok(Self {
            path,
            marker,
            retain: false,
        })
    }

    pub(crate) fn retain_if_unconfirmed(&mut self, error: &str) {
        self.retain |= [
            "cleanup unconfirmed",
            "process group cleanup failed",
            "child cleanup failed",
            "process observation failed",
            "pipe read failed",
            "pipe reader failed",
            "pipe reader startup failed",
        ]
        .iter()
        .any(|reason| error.contains(reason));
    }

    pub(crate) fn retain(&mut self) {
        self.retain = true;
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        if let Some(active) = ACTIVE.get() {
            if let Ok(mut active) = active.lock() {
                active.remove(&self.path);
            }
        }
        if !self.retain {
            let _ = std::fs::remove_dir(&self.marker);
        }
    }
}
