//! Exclusive coordinator lifetime and conservative cleanup of owned video caches.
use std::cell::Cell;
use std::collections::HashSet;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT: AtomicU64 = AtomicU64::new(0);

pub(crate) struct Lease {
    root: PathBuf,
    lock: PathBuf,
    retain: Cell<bool>,
    removed: Cell<bool>,
    released: Cell<bool>,
}

impl Lease {
    pub(crate) fn acquire(root: &Path) -> Result<Self, String> {
        let root = fs::canonicalize(root).map_err(|e| format!("video cache: {e}"))?;
        let lock = root.join(".image2x-video-job");
        // The directory lock spans all child processes and terminal disposition.
        fs::create_dir(&lock).map_err(|e| {
            format!(
                "video cache is busy or recovery is required at {}: {e}",
                lock.display()
            )
        })?;
        Ok(Self {
            root,
            lock,
            retain: Cell::new(false),
            removed: Cell::new(false),
            released: Cell::new(false),
        })
    }

    pub(crate) fn retain_lock(&self) {
        self.retain.set(true);
    }

    pub(crate) fn release(&self) -> Result<(), String> {
        if self.removed.get() || self.released.get() || self.retain.get() {
            return Ok(());
        }
        fs::remove_dir(&self.lock)
            .map_err(|e| format!("video cache lock retained at {}: {e}", self.lock.display()))?;
        self.released.set(true);
        Ok(())
    }

    /// Remove a fully recognized owned cache; recovery and unknown entries block removal.
    pub(crate) fn cleanup(
        &self,
        owned_history: &HashSet<PathBuf>,
        preparing: bool,
    ) -> Result<(), String> {
        let prep_lock = self.root.join(".image2x-preparing");
        if preparing {
            fs::create_dir(&prep_lock).map_err(|e| {
                format!(
                    "video cache retained at {}: preparation is active or unconfirmed: {e}",
                    self.root.display()
                )
            })?;
        }
        let result = (|| {
            let mut plan = Vec::new();
            inspect(
                &self.root,
                &self.root,
                &self.lock,
                &prep_lock,
                preparing,
                owned_history,
                &mut plan,
            )?;
            for (entry, is_dir) in plan {
                if is_dir {
                    fs::remove_dir(&entry)
                } else {
                    fs::remove_file(&entry)
                }
                .map_err(|e| format!("video cache cleanup failed at {}: {e}", entry.display()))?;
            }
            let parent = self.root.parent().ok_or("video cache parent is missing")?;
            let mut destination = None;
            for _ in 0..128 {
                let candidate = parent.join(format!(
                    ".image2x-cleanup-{}-{}",
                    std::process::id(),
                    NEXT.fetch_add(1, Ordering::Relaxed)
                ));
                match fs::create_dir(&candidate) {
                    Ok(()) => {
                        destination = Some(candidate);
                        break;
                    }
                    Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
                    Err(e) => return Err(format!("video cache cleanup reservation: {e}")),
                }
            }
            let destination = destination.ok_or("unable to reserve video cache cleanup")?;
            if let Err(error) = fs::rename(&self.root, &destination) {
                let _ = fs::remove_dir(&destination);
                return Err(format!(
                    "video cache retained at {}: {error}",
                    self.root.display()
                ));
            }
            self.removed.set(true);
            if preparing {
                fs::remove_dir(destination.join(".image2x-preparing")).map_err(|e| {
                    format!(
                        "video cache cleanup retained at {}: {e}",
                        destination.display()
                    )
                })?;
            }
            fs::remove_dir(destination.join(".image2x-video-job"))
                .and_then(|()| fs::remove_dir(&destination))
                .map_err(|e| {
                    format!(
                        "video cache cleanup retained at {}: {e}",
                        destination.display()
                    )
                })?;
            Ok(())
        })();
        if preparing && !self.removed.get() {
            if let Err(error) = fs::remove_dir(&prep_lock) {
                return Err(format!(
                    "video cache retained at {}: unable to release preparation lock: {error}",
                    self.root.display()
                ));
            }
        }
        result
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        if !self.retain.get() && !self.removed.get() && !self.released.get() {
            // A failed removal deliberately leaves the lock rather than deleting cache data.
            let _ = fs::remove_dir(&self.lock);
        }
    }
}

fn numeric_file(name: &str, suffix: &str) -> bool {
    name.strip_suffix(suffix)
        .is_some_and(|stem| !stem.is_empty() && stem.bytes().all(|b| b.is_ascii_digit()))
}

fn marker(directory: &Path) -> Result<serde_json::Value, String> {
    let path = directory.join(".image2x-owner");
    if !fs::symlink_metadata(&path)
        .map_err(|e| format!("video cache ownership: {e}"))?
        .file_type()
        .is_file()
    {
        return Err(format!(
            "video cache ownership is unconfirmed at {}",
            directory.display()
        ));
    }
    serde_json::from_slice(&fs::read(&path).map_err(|e| format!("video cache ownership: {e}"))?)
        .map_err(|e| format!("video cache ownership: {e}"))
}

fn content_attested(root: &Path, key: &str) -> bool {
    let Ok(identity) = serde_json::from_str::<serde_json::Value>(key) else {
        return false;
    };
    let valid_digest = identity["source_sha256"].as_str().is_some_and(|digest| {
        digest.len() == 64 && digest.bytes().all(|byte| byte.is_ascii_hexdigit())
    });
    if identity["schema"].as_str() != Some("video-content-v1")
        || !valid_digest
        || !identity["settings"].is_object()
    {
        return false;
    }
    let proof = root.join(".image2x-source-sha256");
    fs::symlink_metadata(&proof).is_ok_and(|metadata| metadata.file_type().is_file())
        && fs::read(proof).is_ok_and(|bytes| bytes.as_slice() == key.as_bytes())
}

fn fresh_identity(root: &Path, key: &str) -> bool {
    serde_json::from_str::<serde_json::Value>(key)
        .ok()
        .is_some_and(|identity| {
            identity["schema"].as_str() == Some("video-fresh-v1")
                && identity["fresh_cache"].as_str() == root.to_str()
                && identity["request_id"]
                    .as_str()
                    .is_some_and(|id| !id.is_empty())
                && identity["settings"].is_object()
        })
}

fn marker_version(identity: &serde_json::Value) -> Result<Option<&str>, String> {
    match identity.get("identity_version") {
        None => Ok(None),
        Some(serde_json::Value::String(value)) => Ok(Some(value)),
        Some(_) => Err("invalid video cache identity version".into()),
    }
}

fn matching_preparation(root: &Path, child: &Path) -> Result<bool, String> {
    let parent = marker(root)?;
    let child_identity = marker(child)?;
    let parent_key = parent["settings"]["cache_key"]
        .as_str()
        .filter(|key| !key.is_empty());
    let child_key = child_identity["settings"]["cache_key"]
        .as_str()
        .filter(|key| !key.is_empty());
    let Some(key) = parent_key.filter(|key| Some(*key) == child_key) else {
        return Ok(false);
    };
    let parent_source = parent["source"]
        .as_str()
        .filter(|source| !source.is_empty());
    let child_source = child_identity["source"]
        .as_str()
        .filter(|source| !source.is_empty());
    if parent_source.is_none() || child_source.is_none() {
        return Ok(false);
    }
    if parent["settings"]["workspace"].as_str() != root.to_str()
        || child_identity["settings"]["workspace"].as_str() != child.to_str()
    {
        return Ok(false);
    }
    let parent_version = marker_version(&parent)?;
    let child_version = marker_version(&child_identity)?;
    if !matches!(parent_version, None | Some("content-v1"))
        || !matches!(child_version, None | Some("content-v1"))
    {
        return Ok(false);
    }
    // Fresh jobs have no digest attestation; they must identify this exact fresh cache.
    if parent_version.is_none() && child_version.is_none() && parent_source == child_source {
        if fresh_identity(root, key) {
            return Ok(true);
        }
    }
    // Different snapshot/original marker generations are safe only with the exact
    // completed content attestation shared by both cache keys.
    Ok(content_attested(root, key))
}

fn inspect(
    root: &Path,
    folder: &Path,
    job_lock: &Path,
    prep_lock: &Path,
    preparing: bool,
    owned_history: &HashSet<PathBuf>,
    plan: &mut Vec<(PathBuf, bool)>,
) -> Result<(), String> {
    if folder == root
        && preparing
        && !fs::symlink_metadata(root.join(".image2x-owner"))
            .is_ok_and(|metadata| metadata.file_type().is_file())
    {
        return Err(format!(
            "video cache ownership is unconfirmed at {}",
            root.display()
        ));
    }
    if folder == root && root.join(".image2x-owner").exists() {
        let identity = marker(root)?;
        let key = identity["settings"]["cache_key"]
            .as_str()
            .filter(|key| !key.is_empty())
            .ok_or("video cache settings identity is unavailable")?;
        let version = marker_version(&identity)?;
        if identity["settings"]["workspace"].as_str() != root.to_str()
            || identity["source"].as_str().is_none_or(str::is_empty)
            || !matches!(version, None | Some("content-v1"))
            || (!content_attested(root, key) && !(version.is_none() && fresh_identity(root, key)))
        {
            return Err(format!(
                "video cache content attestation is unconfirmed at {}",
                root.display()
            ));
        }
    }
    let mut children = fs::read_dir(folder)
        .map_err(|e| format!("video cache retained at {}: {e}", folder.display()))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("video cache inspection: {e}"))?;
    children.sort_by_key(|entry| entry.file_name());
    let mut markers = Vec::new();
    let folder_name = folder
        .file_name()
        .and_then(|name| name.to_str())
        .unwrap_or("");
    let is_preparation = folder.join(".image2x-owner").is_file();
    let is_segment_root =
        folder_name == "segments" || (folder == root && root.join("identity.json").is_file());
    let in_history = owned_history
        .iter()
        .any(|history| folder.starts_with(history));
    for entry in children {
        let path = entry.path();
        if path == job_lock || (preparing && path == prep_lock) {
            continue;
        }
        let name = entry
            .file_name()
            .to_str()
            .ok_or("video cache contains a non-UTF-8 entry")?
            .to_owned();
        let kind = entry
            .file_type()
            .map_err(|e| format!("video cache inspection: {e}"))?;
        if kind.is_symlink() {
            return Err(format!(
                "video cache retained: unowned symlink {}",
                path.display()
            ));
        }
        if kind.is_dir() {
            let history = name.starts_with("retained-");
            let in_history = owned_history
                .iter()
                .any(|history| path.starts_with(history));
            let allowed = matches!(name.as_str(), "frames" | "scaled" | "clips" | "segments")
                || (name == "data" && in_history)
                || (name.starts_with("segment-") && folder == root && is_preparation)
                || (name.starts_with("proof-") && is_segment_root)
                || (history && owned_history.contains(&path));
            if !allowed {
                return Err(format!(
                    "video recovery data retained at {}",
                    path.display()
                ));
            }
            if name.starts_with("proof-") && !path.join(".complete").is_file() {
                return Err(format!(
                    "incomplete video evidence retained at {}",
                    path.display()
                ));
            }
            if name.starts_with("segment-") && !path.join(".image2x-owner").is_file() {
                return Err(format!(
                    "video cache ownership is unconfirmed at {}",
                    path.display()
                ));
            }
            if name.starts_with("segment-") {
                if !matching_preparation(root, &path)? {
                    return Err(format!(
                        "video cache ownership is unconfirmed at {}",
                        path.display()
                    ));
                }
            }
            if name == "segments" && !path.join(".owner").is_file() {
                return Err(format!(
                    "video cache ownership is unconfirmed at {}",
                    path.display()
                ));
            }
            inspect(
                root,
                &path,
                job_lock,
                prep_lock,
                preparing,
                owned_history,
                plan,
            )?;
            plan.push((path, true));
        } else if kind.is_file() {
            let marker = (name == ".image2x-owner" && is_preparation)
                || (name == ".image2x-source-sha256" && folder == root && is_preparation)
                || (name == ".owner" && folder_name == "segments")
                || (name == "identity.json" && folder == root)
                || (name == ".complete" && folder_name.starts_with("proof-"));
            let frame_folder = matches!(folder_name, "frames" | "scaled")
                || folder_name.starts_with("proof-")
                || in_history;
            let clip_folder = folder_name == "clips" || in_history;
            let allowed = marker
                || (frame_folder && numeric_file(&name, ".png"))
                || (clip_folder && numeric_file(&name, ".mp4"))
                || (name == "video.ini" && is_segment_root)
                || (is_preparation
                    && matches!(
                        name.as_str(),
                        "frames.done"
                            | "audio.wav"
                            | "audio.done"
                            | "converted.mp4"
                            | "converted.done"
                    ))
                || (name == "data"
                    && owned_history
                        .iter()
                        .any(|history| path.starts_with(history)));
            if !allowed {
                return Err(format!(
                    "video recovery data retained at {}",
                    path.display()
                ));
            }
            if marker {
                markers.push((path, false));
            } else {
                plan.push((path, false));
            }
        } else {
            return Err(format!(
                "video cache retained: unexpected entry {}",
                path.display()
            ));
        }
    }
    plan.extend(markers);
    if folder == root
        && !root.join(".image2x-owner").is_file()
        && !root.join("identity.json").is_file()
    {
        return Err(format!(
            "video cache ownership is unconfirmed at {}",
            root.display()
        ));
    }
    Ok(())
}
