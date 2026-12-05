//! Copy recognized original-resolution legacy frames without changing their source.

use std::fs::{self, OpenOptions};
use std::io::{BufReader, Read};
use std::path::Path;

use serde_json::Value;

use crate::ipc::cancel::frames::Cancellation;

pub(crate) fn copy_frames(
    legacy: &Path,
    configuration: &Path,
    destination: &Path,
    source: &Path,
    metadata: &Value,
    digits: usize,
    cancel: &Cancellation,
) -> Result<bool, String> {
    let source_time = fs::metadata(source)
        .and_then(|m| m.modified())
        .map_err(|e| format!("video source timestamp: {e}"))?;
    if !fs::symlink_metadata(legacy)
        .ok()
        .is_some_and(|m| m.file_type().is_dir())
        || !fs::symlink_metadata(configuration).ok().is_some_and(|m| {
            m.file_type().is_file() && m.modified().is_ok_and(|time| time >= source_time)
        })
    {
        return Ok(false);
    }
    let count = match metadata["frame_count"]
        .as_str()
        .and_then(|v| v.parse::<usize>().ok())
    {
        Some(count) if count > 0 => count,
        _ => return Ok(false),
    };
    let width = metadata["width"].as_u64();
    let height = metadata["height"].as_u64();
    if width.is_none() || height.is_none() {
        return Ok(false);
    }
    let entries = match fs::read_dir(legacy) {
        Ok(entries) => entries
            .collect::<Result<Vec<_>, _>>()
            .map_err(|e| format!("legacy frames: {e}"))?,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(e) => return Err(format!("legacy frames: {e}")),
    };
    let mut files = 0;
    for entry in entries {
        let kind = entry
            .file_type()
            .map_err(|e| format!("legacy frames: {e}"))?;
        if kind.is_dir() && entry.file_name() == "ScaledFrames_W2xEX" {
            continue;
        }
        if !kind.is_file() {
            return Ok(false);
        }
        files += 1;
    }
    if files != count {
        return Ok(false);
    }
    for index in 1..=count {
        let file = legacy.join(format!("{index:0width$}.png", width = digits));
        let stat = match fs::symlink_metadata(&file) {
            Ok(stat) if stat.file_type().is_file() => stat,
            _ => return Ok(false),
        };
        if stat.modified().map_or(true, |time| time < source_time) {
            return Ok(false);
        }
        let file = match fs::File::open(&file) {
            Ok(file) => file,
            Err(_) => return Ok(false),
        };
        let reader = match png::Decoder::new(BufReader::new(file)).read_info() {
            Ok(reader) => reader,
            Err(_) => return Ok(false),
        };
        if Some(u64::from(reader.info().width)) != width
            || Some(u64::from(reader.info().height)) != height
        {
            return Ok(false);
        }
    }
    fs::create_dir(destination).map_err(|e| format!("reserve adopted frames: {e}"))?;
    for index in 1..=count {
        if cancel.is_cancelled() {
            return Err("video preparation cancelled".into());
        }
        let name = format!("{index:0width$}.png", width = digits);
        let mut input =
            fs::File::open(legacy.join(&name)).map_err(|e| format!("legacy frame: {e}"))?;
        let mut header = [0; 8];
        input
            .read_exact(&mut header)
            .map_err(|e| format!("legacy frame: {e}"))?;
        if header != *b"\x89PNG\r\n\x1a\n" {
            return Err("legacy frame changed during adoption".into());
        }
        let mut output = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(destination.join(&name))
            .map_err(|e| format!("adopted frame: {e}"))?;
        use std::io::Write;
        output
            .write_all(&header)
            .and_then(|_| std::io::copy(&mut input, &mut output).map(|_| ()))
            .and_then(|_| output.sync_all())
            .map_err(|e| format!("adopted frame: {e}"))?;
    }
    Ok(true)
}
