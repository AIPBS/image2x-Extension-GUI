//! Compatibility checks for legacy and independently owned video checkpoints.

use crate::qt_ini::{IniMap, IniValue};
use crate::video_progress::VideoConfig;

fn value<'a>(map: &'a IniMap, key: &str) -> Result<&'a str, String> {
    match map.get(key) {
        Some(IniValue::String(value)) => Ok(value),
        _ => Err(format!("missing or invalid video configuration: {key}")),
    }
}

fn integer(map: &IniMap, key: &str) -> Result<i32, String> {
    value(map, key)?.parse().map_err(|_| format!("invalid video configuration: {key}"))
}

fn boolean(map: &IniMap, key: &str) -> Result<bool, String> {
    match value(map, key)? {
        "true" | "1" => Ok(true),
        "false" | "0" | "" => Ok(false),
        _ => Err(format!("invalid video configuration: {key}")),
    }
}

pub(crate) fn clips<'a>(map: &'a IniMap) -> Result<&'a str, String> {
    let clips = value(map, "VideoConfiguration/VideoClipsFolderPath")?;
    if clips.is_empty() { return Err("video checkpoint clip directory is empty".into()); }
    Ok(clips)
}

pub(crate) fn matches(map: &IniMap, config: &VideoConfig) -> Result<bool, String> {
    let custom = boolean(map, "VideoConfiguration/CustRes_isEnabled")?;
    Ok(value(map, "VideoConfiguration/EngineName")? == config.engine
        && boolean(map, "VideoConfiguration/isProcessBySegment")?
        && custom == config.custom_enabled
        && integer(map, "VideoConfiguration/DenoiseLevel")? == config.denoise_level
        && (custom || integer(map, "VideoConfiguration/ScaleRatio")? == config.scale_ratio)
        && (!custom || (integer(map, "VideoConfiguration/CustRes_height")? == config.custom_height
            && integer(map, "VideoConfiguration/CustRes_width")? == config.custom_width))
        && boolean(map, "VideoConfiguration/isVideoFrameInterpolationEnabled")? == config.interpolation
        && (!config.interpolation || integer(map, "VideoConfiguration/MultipleOfFPS")? == config.fps_multiple))
}
