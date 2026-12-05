//! Cancellable streamed source identity using the project's existing SHA-256 tool.
use std::fs::{File, OpenOptions};
use std::io::{Read, Write};
use std::path::Path;
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;

fn active(deadline: Instant, cancel: &Cancellation) -> Result<(), String> {
    if cancel.is_cancelled() {
        return Err("video processing cancelled".into());
    }
    if Instant::now() >= deadline {
        return Err("video processing timed out".into());
    }
    Ok(())
}

pub(crate) fn read(
    source: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Option<String>, String> {
    active(deadline, cancel)?;
    let source = std::fs::canonicalize(source).map_err(|e| format!("video source: {e}"))?;
    let file = File::open(&source).map_err(|e| format!("video source: {e}"))?;
    if !file
        .metadata()
        .map_err(|e| format!("video source: {e}"))?
        .is_file()
    {
        return Err("video source is not a regular file".into());
    }
    drop(file);
    let value = source.to_str().ok_or("video source path is not UTF-8")?;
    let parent = source.parent().ok_or("video source directory is missing")?;
    // The shared supervisor owns the process group and pipe readers until reaped.
    let result = crate::engines::frame::pass::process::run_generic(
        Path::new("sha256sum"),
        &["--".into(), value.into()],
        parent,
        deadline,
        cancel,
        true,
    );
    if result.started && !result.finished {
        return Err(format!(
            "video digest process cleanup unconfirmed: {}",
            result.diagnostic
        ));
    }
    active(deadline, cancel)?;
    if result.timed_out {
        return Err("video source digest timed out".into());
    }
    if !result.started || result.exit_code != Some(0) || !result.diagnostic.is_empty() {
        return Ok(None);
    }
    let output = result.stdout.strip_prefix('\\').unwrap_or(&result.stdout);
    let Some(hash) = output.split_whitespace().next() else {
        return Ok(None);
    };
    if hash.len() != 64 || !hash.bytes().all(|byte| byte.is_ascii_hexdigit()) {
        return Ok(None);
    }
    Ok(Some(hash.to_ascii_lowercase()))
}

/// Snapshot into an exclusively owned workspace, streaming and honoring Stop.
pub(crate) fn snapshot(
    source: &Path,
    output: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    let mut input = File::open(source).map_err(|e| format!("video source: {e}"))?;
    if !input
        .metadata()
        .map_err(|e| format!("video source: {e}"))?
        .is_file()
    {
        return Err("video source is not a regular file".into());
    }
    let mut target = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(output)
        .map_err(|e| format!("video snapshot: {e}"))?;
    let mut buffer = [0u8; 65536];
    loop {
        active(deadline, cancel)?;
        let count = input
            .read(&mut buffer)
            .map_err(|e| format!("video source read: {e}"))?;
        if count == 0 {
            break;
        }
        target
            .write_all(&buffer[..count])
            .map_err(|e| format!("video snapshot write: {e}"))?;
    }
    target.flush().map_err(|e| format!("video snapshot: {e}"))?;
    Ok(())
}

/// Compare the original with the snapshot before any terminal disposition.
pub(crate) fn matches(
    source: &Path,
    snapshot: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<bool, String> {
    let mut original = File::open(source).map_err(|e| format!("video source: {e}"))?;
    let mut saved = File::open(snapshot).map_err(|e| format!("video snapshot: {e}"))?;
    if !original
        .metadata()
        .map_err(|e| format!("video source: {e}"))?
        .is_file()
    {
        return Err("video source is not a regular file".into());
    }
    let mut a = [0u8; 65536];
    let mut b = [0u8; 65536];
    loop {
        active(deadline, cancel)?;
        let count = original
            .read(&mut a)
            .map_err(|e| format!("video source read: {e}"))?;
        let mut filled = 0;
        while filled < count {
            let n = saved
                .read(&mut b[filled..count])
                .map_err(|e| format!("video snapshot read: {e}"))?;
            if n == 0 {
                return Ok(false);
            }
            filled += n;
        }
        if a[..count] != b[..count] {
            return Ok(false);
        }
        if count == 0 {
            return Ok(saved
                .read(&mut b[..1])
                .map_err(|e| format!("video snapshot read: {e}"))?
                == 0);
        }
    }
}
