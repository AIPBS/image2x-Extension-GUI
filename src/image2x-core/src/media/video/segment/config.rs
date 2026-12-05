//! Compatibility checks for legacy and independently owned video checkpoints.

use crate::media::video::segment::progress::VideoConfig;
use crate::media::video::segment::scale::Request;
use crate::state::settings::qt_ini::{IniMap, IniValue};
use std::fs;
use std::path::Path;

fn value<'a>(map: &'a IniMap, key: &str) -> Result<&'a str, String> {
    match map.get(key) {
        Some(IniValue::String(value)) => Ok(value),
        _ => Err(format!("missing or invalid video configuration: {key}")),
    }
}

fn integer(map: &IniMap, key: &str) -> Result<i32, String> {
    value(map, key)?
        .parse()
        .map_err(|_| format!("invalid video configuration: {key}"))
}

fn boolean(map: &IniMap, key: &str) -> Result<bool, String> {
    match value(map, key)? {
        "true" | "1" => Ok(true),
        "false" | "0" | "" => Ok(false),
        _ => Err(format!("invalid video configuration: {key}")),
    }
}

pub(crate) fn clips(map: &IniMap) -> Result<&str, String> {
    let clips = value(map, "VideoConfiguration/VideoClipsFolderPath")?;
    if clips.is_empty() {
        return Err("video checkpoint clip directory is empty".into());
    }
    Ok(clips)
}

pub(crate) fn matches(map: &IniMap, config: &VideoConfig) -> Result<bool, String> {
    let custom = boolean(map, "VideoConfiguration/CustRes_isEnabled")?;
    Ok(
        value(map, "VideoConfiguration/EngineName")? == config.engine
            && boolean(map, "VideoConfiguration/isProcessBySegment")?
            && custom == config.custom_enabled
            && integer(map, "VideoConfiguration/DenoiseLevel")? == config.denoise_level
            && (custom || integer(map, "VideoConfiguration/ScaleRatio")? == config.scale_ratio)
            && (!custom
                || (integer(map, "VideoConfiguration/CustRes_height")? == config.custom_height
                    && integer(map, "VideoConfiguration/CustRes_width")? == config.custom_width))
            && boolean(map, "VideoConfiguration/isVideoFrameInterpolationEnabled")?
                == config.interpolation
            && (!config.interpolation
                || integer(map, "VideoConfiguration/MultipleOfFPS")? == config.fps_multiple),
    )
}

/// An invalid checkpoint is retained and can be replaced by an independent
/// cache; actual read errors remain errors instead of being treated as misses.
pub(crate) fn checkpoint_reusable(request: &Request, clips: &Path) -> Result<bool, String> {
    let state = match crate::media::video::orchestration::next(
        &crate::media::video::orchestration::SegmentRequest {
            path: request.config.path.clone(),
            duration: request.duration,
            segment_duration: request.segment_duration,
        },
    ) {
        Ok(state) => state,
        Err(error) if error.starts_with("video checkpoint read:") => return Err(error),
        Err(_) => return Ok(false),
    };
    let last = state["last_clip"]
        .as_i64()
        .ok_or("invalid video checkpoint clip")?;
    let start = state["start_time"]
        .as_i64()
        .ok_or("invalid video checkpoint start")?;
    if start > 0 && last < 0 {
        return Ok(false);
    }
    for number in 0..=last {
        let clip = clips.join(format!("{number}.mp4"));
        match fs::symlink_metadata(clip) {
            Ok(metadata) if metadata.file_type().is_file() && metadata.len() > 0 => {}
            Ok(_) => return Ok(false),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(false),
            Err(error) => return Err(format!("video checkpoint clip: {error}")),
        }
    }
    Ok(true)
}
