//! Cancellable copies into coordinator-owned video workspaces.
use crate::ipc::cancel::frames::Cancellation;
use std::ffi::OsString;
use std::fs;
use std::io::{Read, Write};
use std::path::Path;
use std::time::Instant;

pub(crate) fn copy_frames(
    source: &Path,
    destination: &Path,
    names: &[OsString],
    cancel: &Cancellation,
    deadline: Instant,
) -> Result<(), String> {
    fs::create_dir_all(destination).map_err(|e| format!("video frame staging: {e}"))?;
    for name in names {
        let input = source.join(name);
        if !fs::symlink_metadata(&input)
            .map_err(|e| format!("cached video frame: {e}"))?
            .file_type()
            .is_file()
        {
            return Err("cached video frame is not a regular file".into());
        }
        let output = destination.join(name);
        let mut to = fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&output)
            .map_err(|e| format!("reserve staged video frame: {e}"))?;
        let mut from = fs::File::open(&input).map_err(|e| format!("cached video frame: {e}"))?;
        let mut buffer = [0; 65536];
        loop {
            if cancel.is_cancelled() {
                return Err("video frame staging cancelled".into());
            }
            if Instant::now() >= deadline {
                return Err("video frame staging timed out".into());
            }
            let count = match from.read(&mut buffer) {
                Ok(count) => count,
                Err(error) if error.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(error) => return Err(format!("stage video frame: {error}")),
            };
            if count == 0 {
                break;
            }
            to.write_all(&buffer[..count])
                .map_err(|e| format!("stage video frame: {e}"))?;
        }
    }
    Ok(())
}
