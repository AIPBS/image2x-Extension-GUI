//! Exact snapshots for complete, owned video segment frames.
use crate::ipc::cancel::frames::Cancellation;
use serde_json::{json, Value};
use std::ffi::OsString;
use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT: AtomicU64 = AtomicU64::new(0);

fn same(left: &Path, right: &Path, cancel: &Cancellation) -> Result<bool, String> {
    for path in [left, right] {
        if !fs::symlink_metadata(path)
            .map_err(|e| format!("video evidence: {e}"))?
            .file_type()
            .is_file()
        {
            return Ok(false);
        }
    }
    let mut left = fs::File::open(left).map_err(|e| format!("video evidence: {e}"))?;
    let mut right = fs::File::open(right).map_err(|e| format!("video evidence: {e}"))?;
    let mut a = [0u8; 65536];
    let mut b = [0u8; 65536];
    loop {
        if cancel.is_cancelled() {
            return Err("video processing cancelled".into());
        }
        let count = left
            .read(&mut a)
            .map_err(|e| format!("video evidence: {e}"))?;
        if right.read_exact(&mut b[..count]).is_err() || a[..count] != b[..count] {
            return Ok(false);
        }
        if count == 0 {
            return Ok(right
                .read(&mut b[..1])
                .map_err(|e| format!("video evidence: {e}"))?
                == 0);
        }
    }
}

/// One segment's owned snapshot: the root that holds its proofs and the values
/// that identify it.
pub(crate) struct Snapshot<'a> {
    pub root: &'a Path,
    pub start: i32,
    pub duration: i32,
    pub identity: &'a str,
    pub width: u32,
    pub height: u32,
}

fn manifest(
    start: i32,
    duration: i32,
    identity: &str,
    width: u32,
    height: u32,
    names: &[OsString],
) -> Result<Value, String> {
    let names = names
        .iter()
        .map(|name| {
            name.to_str()
                .map(str::to_owned)
                .ok_or("video evidence filename is not UTF-8")
        })
        .collect::<Result<Vec<_>, _>>()?;
    Ok(
        json!({"identity": identity, "start": start, "duration": duration,
        "width": width, "height": height, "frames": names}),
    )
}

/// Keep a private byte-for-byte snapshot; a final marker publishes its completeness.
pub(crate) fn write(
    snapshot: &Snapshot<'_>,
    frames: &Path,
    cancel: &Cancellation,
) -> Result<(), String> {
    let start = snapshot.start;
    let duration = snapshot.duration;
    let mut names = fs::read_dir(frames)
        .map_err(|e| format!("video evidence: {e}"))?
        .map(|entry| entry.map(|entry| entry.file_name()))
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("video evidence: {e}"))?;
    names.sort();
    let data = manifest(
        start,
        duration,
        snapshot.identity,
        snapshot.width,
        snapshot.height,
        &names,
    )?;
    for _ in 0..128 {
        let directory = snapshot.root.join(format!(
            "proof-{start}-{duration}-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        match fs::create_dir(&directory) {
            Ok(()) => {
                for name in &names {
                    if cancel.is_cancelled() {
                        return Err("video processing cancelled".into());
                    }
                    let source = frames.join(name);
                    if !fs::symlink_metadata(&source)
                        .map_err(|e| format!("video evidence: {e}"))?
                        .file_type()
                        .is_file()
                    {
                        return Err("video evidence frame is not a regular file".into());
                    }
                    let mut input =
                        fs::File::open(source).map_err(|e| format!("video evidence: {e}"))?;
                    let mut output = OpenOptions::new()
                        .write(true)
                        .create_new(true)
                        .open(directory.join(name))
                        .map_err(|e| format!("video evidence: {e}"))?;
                    std::io::copy(&mut input, &mut output)
                        .map_err(|e| format!("video evidence: {e}"))?;
                    output
                        .sync_all()
                        .map_err(|e| format!("video evidence: {e}"))?;
                }
                let mut marker = OpenOptions::new()
                    .write(true)
                    .create_new(true)
                    .open(directory.join(".complete"))
                    .map_err(|e| format!("video evidence: {e}"))?;
                serde_json::to_writer(&mut marker, &data)
                    .map_err(|e| format!("video evidence: {e}"))?;
                return marker
                    .flush()
                    .and_then(|()| marker.sync_all())
                    .map_err(|e| format!("video evidence: {e}"));
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("reserve video evidence: {e}")),
        }
    }
    Err("unable to reserve video evidence".into())
}

/// A cache is proven only if every byte matches a complete owned snapshot.
pub(crate) fn check(
    snapshot: &Snapshot<'_>,
    frames: &Path,
    names: &[OsString],
    cancel: &Cancellation,
) -> Result<bool, String> {
    let expected = manifest(
        snapshot.start,
        snapshot.duration,
        snapshot.identity,
        snapshot.width,
        snapshot.height,
        names,
    )?;
    let prefix = format!("proof-{}-{}-", snapshot.start, snapshot.duration);
    for entry in fs::read_dir(snapshot.root).map_err(|e| format!("video evidence: {e}"))? {
        let entry = entry.map_err(|e| format!("video evidence: {e}"))?;
        if !entry.file_name().to_string_lossy().starts_with(&prefix)
            || !entry
                .file_type()
                .map_err(|e| format!("video evidence: {e}"))?
                .is_dir()
        {
            continue;
        }
        let Ok(bytes) = fs::read(entry.path().join(".complete")) else {
            continue;
        };
        if serde_json::from_slice::<Value>(&bytes).ok().as_ref() != Some(&expected) {
            continue;
        }
        let mut matches = true;
        for name in names {
            if !same(&frames.join(name), &entry.path().join(name), cancel)? {
                matches = false;
                break;
            }
        }
        if matches {
            return Ok(true);
        }
    }
    Ok(false)
}
