//! Update legacy segment checkpoints while retaining the existing INI format.

use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;

use serde::Deserialize;

static LOCK: Mutex<()> = Mutex::new(());
static NEXT: AtomicU64 = AtomicU64::new(0);

/// Values shared with the existing segment-resume readers.
#[derive(Debug, Deserialize)]
pub struct Progress {
    pub path: String,
    pub start_time: i32,
    pub split_complete: bool,
    pub scale_complete: bool,
    pub old_segment_duration: i32,
    pub last_video_clip: i32,
}

/// Complete a segment and persist the checkpoint for the next segment.
#[derive(Debug, Deserialize)]
pub struct SegmentAdvance {
    pub path: String,
    pub start_time: i32,
    pub segment_duration: i32,
    pub video_clip: i32,
}

pub fn advance(segment: &SegmentAdvance) -> Result<i32, String> {
    if segment.start_time < 0 || segment.segment_duration <= 0 || segment.video_clip < 0 {
        return Err("invalid completed video segment".into());
    }
    let start_time = segment
        .start_time
        .checked_add(segment.segment_duration)
        .ok_or("video segment time overflow")?;
    write(&Progress {
        path: segment.path.clone(),
        start_time,
        split_complete: false,
        scale_complete: false,
        old_segment_duration: -1,
        last_video_clip: segment.video_clip,
    })?;
    Ok(start_time)
}

/// Initial settings consumed by the legacy checkpoint readers.
#[derive(Debug, Deserialize)]
pub struct VideoConfig {
    pub path: String,
    pub scale_ratio: i32,
    pub denoise_level: i32,
    pub custom_enabled: bool,
    pub custom_height: i32,
    pub custom_width: i32,
    pub engine: String,
    pub segmented: bool,
    pub clips_path: String,
    pub clips_name: String,
    pub interpolation: bool,
    pub fps_multiple: i32,
}

fn ini_string(value: &str) -> Result<String, String> {
    if value.contains(['\n', '\r', '\0']) {
        return Err("video configuration text contains a control character".into());
    }
    let value = if value.starts_with('@') {
        format!("@{value}")
    } else {
        value.to_owned()
    };
    Ok(format!(
        "\"{}\"",
        value.replace('\\', "\\\\").replace('"', "\\\"")
    ))
}

/// Initialize configuration and progress together before segment processing.
pub fn initialize(config: &VideoConfig) -> Result<(), String> {
    let video = vec![
        ("ScaleRatio", config.scale_ratio.to_string()),
        ("DenoiseLevel", config.denoise_level.to_string()),
        ("CustRes_isEnabled", config.custom_enabled.to_string()),
        ("CustRes_height", config.custom_height.to_string()),
        ("CustRes_width", config.custom_width.to_string()),
        ("EngineName", ini_string(&config.engine)?),
        ("isProcessBySegment", config.segmented.to_string()),
        ("VideoClipsFolderPath", ini_string(&config.clips_path)?),
        ("VideoClipsFolderName", ini_string(&config.clips_name)?),
        (
            "isVideoFrameInterpolationEnabled",
            config.interpolation.to_string(),
        ),
        ("MultipleOfFPS", config.fps_multiple.to_string()),
    ];
    let progress = vec![
        ("StartTime", "0".into()),
        ("isSplitComplete", "false".into()),
        ("isScaleComplete", "false".into()),
        ("OLDSegmentDuration", "-1".into()),
        ("LastVideoClipNo", "-1".into()),
    ];
    let warning = vec![("EN", ini_string("Do not modify this file! It may cause the program to crash! If problems occur after the modification, delete this file and restart the program.")?)];
    update(
        &config.path,
        &[
            ("Warning", warning),
            ("VideoConfiguration", video),
            ("Progress", progress),
        ],
    )
}

/// Persist one complete checkpoint without discarding other INI sections.
pub fn write(progress: &Progress) -> Result<(), String> {
    write_inner(progress, None, None, None, None)
}

/// Persist interpolation EOF state together with its ordinary checkpoint fields.
pub(crate) fn write_eof(
    progress: &Progress,
    duration: i32,
    pending: bool,
    complete: bool,
    prepared_split: bool,
) -> Result<(), String> {
    if duration <= 0 || (pending && complete) {
        return Err("invalid video EOF checkpoint".into());
    }
    write_inner(
        progress,
        Some(duration),
        Some(pending),
        Some(complete),
        Some(prepared_split),
    )
}

fn write_inner(
    progress: &Progress,
    duration: Option<i32>,
    pending: Option<bool>,
    complete: Option<bool>,
    prepared_split: Option<bool>,
) -> Result<(), String> {
    let mut values = vec![
        ("StartTime", progress.start_time.to_string()),
        ("isSplitComplete", progress.split_complete.to_string()),
        ("isScaleComplete", progress.scale_complete.to_string()),
        (
            "OLDSegmentDuration",
            progress.old_segment_duration.to_string(),
        ),
        ("LastVideoClipNo", progress.last_video_clip.to_string()),
    ];
    if let Some(duration) = duration {
        values.push(("TotalDuration", duration.to_string()));
    }
    if let Some(pending) = pending {
        values.push(("EofSplit", pending.to_string()));
    }
    if let Some(complete) = complete {
        values.push(("EofComplete", complete.to_string()));
    }
    if let Some(prepared_split) = prepared_split {
        values.push(("PreparedSplit", prepared_split.to_string()));
    }
    update(&progress.path, &[("Progress", values)])
}

fn update(path: &str, sections: &[(&str, Vec<(&str, String)>)]) -> Result<(), String> {
    let path = Path::new(path);
    let parent = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    // The lock serializes this process's read-modify-write transactions; it is
    // held until the atomic replacement, not across any child process.
    let _guard = LOCK
        .lock()
        .map_err(|_| "video checkpoint lock is poisoned")?;
    let original = match fs::read_to_string(path) {
        Ok(text) => text,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => String::new(),
        Err(e) => return Err(format!("video checkpoint read: {e}")),
    };
    let mut output = String::new();
    let mut current = None;
    let mut inserted = vec![false; sections.len()];
    for line in original.lines() {
        let trimmed = line.trim();
        if trimmed.starts_with('[') && trimmed.ends_with(']') {
            let section = &trimmed[1..trimmed.len() - 1];
            current = sections.iter().position(|(name, _)| *name == section);
            if let Some(index) = current.filter(|index| !inserted[*index]) {
                output.push_str(line);
                output.push('\n');
                for (key, value) in &sections[index].1 {
                    output.push_str(&format!("{key}={value}\n"));
                }
                inserted[index] = true;
                continue;
            }
        }
        if current.is_some_and(|index| {
            trimmed.split_once('=').is_some_and(|(key, _)| {
                sections[index]
                    .1
                    .iter()
                    .any(|(name, _)| *name == key.trim())
            })
        }) {
            continue;
        }
        output.push_str(line);
        output.push('\n');
    }
    for (index, (section, values)) in sections.iter().enumerate() {
        if !inserted[index] {
            output.push_str(&format!("[{section}]\n"));
            for (key, value) in values {
                output.push_str(&format!("{key}={value}\n"));
            }
        }
    }
    for _ in 0..128 {
        let file = parent.join(format!(
            ".image2x-progress-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        let mut temporary = match OpenOptions::new().write(true).create_new(true).open(&file) {
            Ok(file) => file,
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("video checkpoint staging: {e}")),
        };
        let result = temporary
            .write_all(output.as_bytes())
            .and_then(|_| temporary.flush())
            .and_then(|_| fs::rename(&file, path));
        if result.is_err() {
            let _ = fs::remove_file(&file);
        }
        return result.map_err(|e| format!("video checkpoint update: {e}"));
    }
    Err("unable to reserve video checkpoint staging file".into())
}
