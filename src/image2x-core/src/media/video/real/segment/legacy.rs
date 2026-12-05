//! Recovery of compatible legacy segment checkpoints.

use super::{copy_frames, names, text, Job};
use serde_json::Value;
use std::fs;
use std::path::Path;

pub(super) fn recover(
    job: &Job<'_>,
    plan: &Value,
    old_config: &Path,
    config: &Path,
    split: &Path,
    scaled: &Path,
    existing: bool,
) -> Result<Option<String>, String> {
    let source_time = fs::metadata(job.source)
        .and_then(|m| m.modified())
        .map_err(|e| format!("video source timestamp: {e}"))?;
    let cache_proven = job.request.interpolation.is_none() && plan["cache"].as_str() == Some("matching_legacy_configuration")
        && fs::symlink_metadata(old_config).ok().is_some_and(|m|
            m.file_type().is_file() && m.modified().is_ok_and(|time| time >= source_time))
        // Legacy checkpoints do not record model or encoding options, so
        // completed clips cannot establish the currently selected settings.
        && plan["checkpoint"]["last_clip"].as_i64() == Some(-1);
    let mut legacy_unproven = None;
    if cache_proven && !existing {
        let checkpoint = &plan["checkpoint"];
        let last = checkpoint["last_clip"]
            .as_i64()
            .and_then(|n| i32::try_from(n).ok())
            .ok_or("invalid legacy video clip checkpoint")?;
        let stage = checkpoint["stage"]
            .as_str()
            .ok_or("invalid legacy video stage")?;
        let old_split = Path::new(
            plan["names"]["split"]
                .as_str()
                .ok_or("legacy video frames missing")?,
        );
        let old_scaled = Path::new(
            plan["names"]["scaled"]
                .as_str()
                .ok_or("legacy scaled frames missing")?,
        );
        if stage == "scale" || stage == "assemble" {
            if stage == "assemble" {
                legacy_unproven = Some("legacy scaled frames have no model identity".into());
            }
            let originals = if old_split.exists() {
                match names(old_split) {
                    Ok(names) => names,
                    Err(error) => {
                        legacy_unproven = Some(format!("legacy frame folder is unproven: {error}"));
                        Vec::new()
                    }
                }
            } else {
                Vec::new()
            };
            for name in &originals {
                if fs::metadata(old_split.join(name))
                    .and_then(|m| m.modified())
                    .map_err(|e| e.to_string())?
                    < source_time
                {
                    legacy_unproven = Some("legacy video frame predates the source".to_owned());
                }
                if crate::media::video::real::legacy::frame_scale(
                    &old_split.join(name),
                    job.width,
                    job.height,
                )? != Some(1)
                {
                    legacy_unproven =
                        Some("legacy intermediate frames have no model identity".into());
                }
            }
            copy_frames(old_split, split, &originals, job.cancellation, job.deadline)?;
            if old_scaled.is_dir() {
                let scaled_names = match names(old_scaled) {
                    Ok(names) => names,
                    Err(error) => {
                        legacy_unproven =
                            Some(format!("legacy scaled folder is unproven: {error}"));
                        Vec::new()
                    }
                };
                if !scaled_names.is_empty() {
                    legacy_unproven = Some("legacy scaled frames have no model identity".into());
                }
                for name in &scaled_names {
                    if fs::metadata(old_scaled.join(name))
                        .and_then(|m| m.modified())
                        .map_err(|e| e.to_string())?
                        < source_time
                    {
                        legacy_unproven =
                            Some("legacy scaled frame predates the source".to_owned());
                    }
                }
                copy_frames(
                    old_scaled,
                    scaled,
                    &scaled_names,
                    job.cancellation,
                    job.deadline,
                )?;
            }
        }
        let progress = crate::media::video::segment::progress::Progress {
            path: text(config)?,
            start_time: checkpoint["start_time"]
                .as_i64()
                .and_then(|n| i32::try_from(n).ok())
                .ok_or("invalid legacy video time")?,
            split_complete: checkpoint["split_complete"]
                .as_bool()
                .ok_or("invalid legacy video checkpoint")?,
            scale_complete: checkpoint["scale_complete"]
                .as_bool()
                .ok_or("invalid legacy video checkpoint")?,
            old_segment_duration: checkpoint["old_duration"]
                .as_i64()
                .and_then(|n| i32::try_from(n).ok())
                .ok_or("invalid legacy video duration")?,
            last_video_clip: last,
        };
        crate::media::video::segment::progress::write(&progress)?;
    }
    Ok(legacy_unproven)
}
