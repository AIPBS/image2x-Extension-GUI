//! Non-destructive checks before adopting completed legacy video clips.

use std::path::Path;
use std::time::SystemTime;
use std::io::Read;

pub(crate) fn clips_reusable(config: &Path, source: &Path, source_time: SystemTime, last: i32) -> bool {
    if last < 0 { return true; }
    let Some(parent) = source.parent() else { return false; };
    let Ok(bytes) = std::fs::read(config) else { return false; };
    let Ok(map) = crate::qt_ini::parse(&bytes, true) else { return false; };
    let Some(crate::qt_ini::IniValue::String(path)) = map.get("VideoConfiguration/VideoClipsFolderPath") else {
        return false;
    };
    let path = Path::new(path);
    if !std::fs::symlink_metadata(path).ok().is_some_and(|m| m.file_type().is_dir()) {
        return false;
    }
    let Ok(path) = std::fs::canonicalize(path) else { return false; };
    if path.parent() != Some(parent) { return false; }
    (0..=last).all(|number| {
        std::fs::symlink_metadata(path.join(format!("{number}.mp4"))).ok().is_some_and(|metadata|
            metadata.file_type().is_file() && metadata.len() > 0
                && metadata.modified().is_ok_and(|time| time >= source_time))
    })
}

pub(crate) fn frame_scale(path: &Path, width: u32, height: u32) -> Result<Option<u32>, String> {
    let metadata = std::fs::symlink_metadata(path).map_err(|e| format!("video recovery frame: {e}"))?;
    if !metadata.file_type().is_file() { return Ok(None); }
    let file = std::fs::File::open(path).map_err(|e| format!("video recovery frame: {e}"))?;
    let reader = match png::Decoder::new(std::io::BufReader::new(file)).read_info() {
        Ok(reader) => reader,
        Err(_) => return Ok(None),
    };
    let info = reader.info();
    if width == 0 || height == 0 || info.width % width != 0 || info.height % height != 0 {
        return Ok(None);
    }
    let scale = info.width / width;
    Ok((scale > 0 && scale == info.height / height).then_some(scale))
}

pub(crate) fn same_bytes(left: &Path, right: &Path, deadline: std::time::Instant,
    cancel: &crate::frame_cancel::Cancellation) -> Result<bool, String> {
    let mut left = std::fs::File::open(left).map_err(|e| format!("video recovery frame: {e}"))?;
    let mut right = std::fs::File::open(right).map_err(|e| format!("video source frame: {e}"))?;
    let mut a = [0; 65536];
    let mut b = [0; 65536];
    loop {
        if cancel.is_cancelled() { return Err("video recovery cancelled".into()); }
        if std::time::Instant::now() >= deadline { return Err("video recovery timed out".into()); }
        let count = left.read(&mut a).map_err(|e| format!("video recovery frame: {e}"))?;
        if let Err(error) = right.read_exact(&mut b[..count]) {
            if error.kind() == std::io::ErrorKind::UnexpectedEof { return Ok(false); }
            return Err(format!("video source frame: {error}"));
        }
        if a[..count] != b[..count] { return Ok(false); }
        if count == 0 {
            return Ok(right.read(&mut b[..1]).map_err(|e| format!("video source frame: {e}"))? == 0);
        }
    }
}
