//! Conservative cleanup of attested, exclusively owned video workspaces.

use serde_json::Value;
use std::fs;
use std::path::Path;

fn regular(path: &Path) -> bool {
    fs::symlink_metadata(path).is_ok_and(|metadata| metadata.file_type().is_file())
}

fn owner(path: &Path) -> Result<Option<Value>, String> {
    if !regular(path) {
        return Ok(None);
    }
    let bytes = fs::read(path).map_err(|e| format!("video cache owner: {e}"))?;
    Ok(serde_json::from_slice(&bytes).ok())
}

fn attested(directory: &Path, key: &str) -> Result<bool, String> {
    let proof = directory.join(".image2x-source-sha256");
    if !regular(&proof) {
        return Ok(false);
    }
    let bytes = fs::read(proof).map_err(|e| format!("video cache attestation: {e}"))?;
    let identity = owner(&directory.join(".image2x-owner"))?;
    Ok(bytes == key.as_bytes()
        && identity
            .as_ref()
            .and_then(|v| v["settings"]["cache_key"].as_str())
            == Some(key))
}

fn numbered(name: &str, prefix: &str) -> bool {
    name.strip_prefix(prefix)
        .is_some_and(|n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()))
}

fn frames(directory: &Path) -> Result<bool, String> {
    for entry in fs::read_dir(directory).map_err(|e| format!("video workspace inspection: {e}"))? {
        let entry = entry.map_err(|e| format!("video workspace inspection: {e}"))?;
        let kind = entry
            .file_type()
            .map_err(|e| format!("video workspace inspection: {e}"))?;
        let name = entry.file_name().to_string_lossy().into_owned();
        if kind.is_file() {
            let Some(number) = name.strip_suffix(".png") else {
                return Ok(false);
            };
            if number.is_empty() || !number.bytes().all(|b| b.is_ascii_digit()) {
                return Ok(false);
            }
        } else if kind.is_dir() && (name == "input" || numbered(&name, "engine-pass-")) {
            if !frames(&entry.path())? {
                return Ok(false);
            }
        } else {
            // Unknown and recovery paths must not be recursively removed.
            return Ok(false);
        }
    }
    Ok(true)
}

/// Returns false without deleting when ownership or recovery status is unclear.
pub(crate) fn cleanup(
    root: &Path,
    snapshot: &Path,
    source: &Path,
    key: &str,
    verified: bool,
) -> Result<bool, String> {
    if !fs::symlink_metadata(root)
        .map_err(|e| format!("video workspace: {e}"))?
        .file_type()
        .is_dir()
    {
        return Ok(false);
    }
    let prepared = root.join("prepared");
    if !fs::symlink_metadata(&prepared)
        .map_err(|e| format!("video preparation workspace: {e}"))?
        .file_type()
        .is_dir()
    {
        return Ok(false);
    }
    let Some(child) = owner(&prepared.join(".image2x-owner"))? else {
        return Ok(false);
    };
    if child["settings"]["cache_key"].as_str() != Some(key) {
        return Ok(false);
    }
    let source = source.to_str().ok_or("video source path is not UTF-8")?;
    let snapshot_text = snapshot
        .to_str()
        .ok_or("video snapshot path is not UTF-8")?;
    let valid_child = if child["identity_version"].as_str() == Some("content-v1") {
        verified && child["source"].as_str() == Some(source)
    } else {
        child["source"].as_str() == Some(snapshot_text)
            || (verified && (attested(root, key)? || attested(&prepared, key)?))
    };
    if !valid_child {
        return Ok(false);
    }
    let parent_marker = root.join(".image2x-owner");
    if parent_marker.exists() && (!verified || !attested(root, key)?) {
        return Ok(false);
    }
    for entry in fs::read_dir(root).map_err(|e| format!("video workspace inspection: {e}"))? {
        let entry = entry.map_err(|e| format!("video workspace inspection: {e}"))?;
        let kind = entry
            .file_type()
            .map_err(|e| format!("video workspace inspection: {e}"))?;
        let path = entry.path();
        let name = entry.file_name().to_string_lossy().into_owned();
        if path == snapshot && kind.is_file() {
            continue;
        }
        if kind.is_file()
            && (name == ".image2x-owner" || name == ".image2x-source-sha256")
            && verified
        {
            if !attested(root, key)? {
                return Ok(false);
            }
        } else if kind.is_dir() && name == "prepared" {
            for item in
                fs::read_dir(&path).map_err(|e| format!("video workspace inspection: {e}"))?
            {
                let item = item.map_err(|e| format!("video workspace inspection: {e}"))?;
                let item_kind = item
                    .file_type()
                    .map_err(|e| format!("video workspace inspection: {e}"))?;
                let item_name = item.file_name().to_string_lossy().into_owned();
                if item_name == ".image2x-source-sha256"
                    && (!verified || !attested(&prepared, key)?)
                {
                    return Ok(false);
                }
                if item_kind.is_dir() && item_name == "frames" {
                    if !frames(&item.path())? {
                        return Ok(false);
                    }
                } else if !item_kind.is_file()
                    || !matches!(
                        item_name.as_str(),
                        ".image2x-owner"
                            | ".image2x-source-sha256"
                            | "converted.mp4"
                            | "converted.done"
                            | "audio.wav"
                            | "audio.done"
                            | "frames.done"
                    )
                {
                    return Ok(false);
                }
            }
        } else if kind.is_dir()
            && (numbered(&name, "engine-pass-")
                || numbered(&name, "engine-segment-")
                || numbered(&name, "fresh-")
                || numbered(&name, "evidence-"))
        {
            if !frames(&path)? {
                return Ok(false);
            }
        } else {
            return Ok(false);
        }
    }
    fs::remove_dir_all(root).map_err(|e| format!("video workspace cleanup: {e}"))?;
    Ok(true)
}
