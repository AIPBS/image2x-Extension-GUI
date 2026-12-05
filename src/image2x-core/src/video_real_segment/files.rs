//! File helpers shared by Real video segment stages.

use super::VideoStages;
use std::ffi::OsString;
use std::fs;
use std::path::Path;

impl VideoStages<'_> {
    pub(super) fn record_retained(&mut self, path: &Path) {
        self.retain_recovery = true;
        let notice = format!("Video recovery data retained at {}", path.display());
        self.recovery_notice = Some(match self.recovery_notice.take() {
            Some(previous) => format!("{previous}\n{notice}"),
            None => notice,
        });
    }
}

pub(super) fn text(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "video path is not UTF-8".into())
}

pub(super) fn names(folder: &Path) -> Result<Vec<OsString>, String> {
    if !fs::symlink_metadata(folder)
        .map_err(|e| format!("video frame folder: {e}"))?
        .file_type()
        .is_dir()
    {
        return Err("video frame folder is not an owned directory".into());
    }
    let mut result = Vec::new();
    for entry in fs::read_dir(folder).map_err(|e| format!("video frame folder: {e}"))? {
        let entry = entry.map_err(|e| format!("video frame folder: {e}"))?;
        if entry.file_type().map_err(|e| e.to_string())?.is_file()
            && entry
                .path()
                .extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("png"))
        {
            result.push(entry.file_name());
        }
    }
    result.sort();
    Ok(result)
}
