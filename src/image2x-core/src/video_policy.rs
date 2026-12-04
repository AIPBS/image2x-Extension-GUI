//! Video segment and output planning without model execution.

use std::fs;
use std::path::Path;

use serde::Deserialize;
use serde_json::{json, Value};

/// Non-model decisions requested by the video presentation layer.
#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum VideoPolicy {
    Segment {
        enabled: bool,
        duration: i32,
        segment_duration: i32,
    },
    SegmentWindow {
        duration: i32,
        start: i32,
        segment_duration: i32,
        resumed_duration: Option<i32>,
    },
    Clips {
        directory: String,
    },
    MultiplyFps {
        fps: String,
        multiple: u64,
    },
    Bitrate {
        width: i32,
        height: i32,
        fps: String,
        interpolation_multiple: Option<u32>,
    },
    Output {
        width: i32,
        height: i32,
        fps: String,
        interpolation_multiple: Option<u32>,
        bitrate_kbps: i32,
        custom_resolution: bool,
        custom_width: i32,
        custom_height: i32,
        overscaled: bool,
        source_width: i32,
        source_height: i32,
        scale: i32,
        aspect: String,
    },
}

fn bitrate(width: i32, height: i32, fps: &str, interpolation: Option<u32>) -> Option<i32> {
    if width <= 0 || height <= 0 {
        return None;
    }
    let rate = fps.split_once('/').and_then(|(a, b)| {
        let numerator = a.parse::<f64>().ok()?;
        let denominator = b.parse::<f64>().ok()?;
        (numerator > 0.0 && denominator > 0.0).then_some(numerator / denominator)
    });
    let fps_factor = rate.map_or(1.0, |fps| (fps / 24.0 * 0.75).max(1.0));
    let multiplier = interpolation.map_or(1.0, |multiple| multiple as f64 * 0.75);
    let result = (f64::from(width.min(height)) * 6.0 * fps_factor * multiplier).round();
    if !result.is_finite() || result > f64::from(i32::MAX) {
        return None;
    }
    Some(result as i32)
}

/// Calculate a plan or return a diagnostic for invalid settings.
pub fn run(request: &VideoPolicy) -> Result<Value, String> {
    match request {
        VideoPolicy::Segment {
            enabled,
            duration,
            segment_duration,
        } => {
            if *segment_duration <= 0 {
                return Err("segment duration must be positive".into());
            }
            Ok(json!({"enabled": *enabled && duration > segment_duration}))
        }
        VideoPolicy::SegmentWindow {
            duration,
            start,
            segment_duration,
            resumed_duration,
        } => {
            if *start < 0 || *duration <= *start || *segment_duration <= 0 {
                return Err("invalid segment bounds".into());
            }
            let length = resumed_duration.unwrap_or((*duration - *start).min(*segment_duration));
            if length <= 0 || length > *duration - *start {
                return Err("invalid resumed segment duration".into());
            }
            Ok(json!({"duration": length}))
        }
        VideoPolicy::Clips { directory } => {
            let directory = Path::new(directory);
            let entries = fs::read_dir(directory)
                .map_err(|e| format!("video clips: {e}"))?
                .collect::<Result<Vec<_>, _>>()
                .map_err(|e| format!("video clips: {e}"))?;
            let mut clips = Vec::new();
            for number in 0..entries.len() {
                let file = directory.join(format!("{number}.mp4"));
                if file.is_file() {
                    clips.push(file.to_string_lossy().into_owned());
                }
            }
            if clips.is_empty() {
                return Err("no video clips are available for assembly".into());
            }
            Ok(json!({"clips": clips}))
        }
        VideoPolicy::MultiplyFps { fps, multiple } => {
            let (numerator, denominator) = fps.split_once('/').ok_or("invalid frame rate")?;
            let numerator = numerator.parse::<u64>().map_err(|_| "invalid frame rate")?;
            let denominator = denominator
                .parse::<u64>()
                .map_err(|_| "invalid frame rate")?;
            if numerator == 0 || denominator == 0 || *multiple == 0 {
                return Err("frame rate and multiplier must be positive".into());
            }
            let numerator = numerator
                .checked_mul(*multiple)
                .ok_or("frame rate overflow")?;
            Ok(json!({"fps": format!("{numerator}/{denominator}")}))
        }
        VideoPolicy::Bitrate {
            width,
            height,
            fps,
            interpolation_multiple,
        } => Ok(json!({"bitrate_kbps": bitrate(*width, *height, fps, *interpolation_multiple)})),
        VideoPolicy::Output {
            width,
            height,
            fps,
            interpolation_multiple,
            bitrate_kbps,
            custom_resolution,
            custom_width,
            custom_height,
            overscaled,
            source_width,
            source_height,
            scale,
            aspect,
        } => {
            let mut selected = if *bitrate_kbps > 0 {
                Some(*bitrate_kbps)
            } else {
                bitrate(*width, *height, fps, *interpolation_multiple)
            };
            let mut filter = None;
            if *custom_resolution || *overscaled {
                if *bitrate_kbps <= 0 {
                    selected = Some(custom_width.min(custom_height).saturating_mul(6));
                }
                if *custom_resolution {
                    if *custom_width <= 0 || *custom_height <= 0 {
                        return Err("custom video dimensions must be positive".into());
                    }
                    filter = Some(match aspect.as_str() {
                        "ignore" => format!("scale={custom_width}:{custom_height}"),
                        "fit" if custom_width >= custom_height => {
                            format!("scale=-2:{custom_height}")
                        }
                        "fit" => format!("scale={custom_width}:-2"),
                        "expand" if custom_width >= custom_height => {
                            format!("scale={custom_width}:-2")
                        }
                        "expand" => format!("scale=-2:{custom_height}"),
                        _ => return Err("unknown video aspect mode".into()),
                    });
                } else {
                    let width = source_width
                        .checked_mul(*scale)
                        .ok_or("video width overflow")?;
                    let height = source_height
                        .checked_mul(*scale)
                        .ok_or("video height overflow")?;
                    if width <= 0 || height <= 0 {
                        return Err("invalid video output dimensions".into());
                    }
                    filter = Some(format!("scale={width}:{height}"));
                }
            }
            let mut options = Vec::<String>::new();
            if let Some(value) = selected {
                options.extend(["-b:v".into(), format!("{value}k")]);
            }
            if let Some(value) = filter {
                options.extend(["-vf".into(), value]);
            }
            Ok(json!({"options": options}))
        }
    }
}
