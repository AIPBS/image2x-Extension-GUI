//! Determine the next video segment stage from the persisted checkpoint.

use std::fs;

use serde::Deserialize;
use serde_json::{json, Value};

use crate::state::settings::qt_ini::{self, IniMap, IniValue};

/// A bounded decision for the current segment.
#[derive(Debug, Deserialize)]
pub struct SegmentRequest {
    pub path: String,
    pub duration: i32,
    pub segment_duration: i32,
}

fn integer(map: &IniMap, key: &str, default: i32) -> Result<i32, String> {
    match map.get(key) {
        None => Ok(default),
        Some(IniValue::String(value)) => value.parse().map_err(|_| format!("invalid {key}")),
        _ => Err(format!("invalid {key}")),
    }
}

fn boolean(map: &IniMap, key: &str) -> Result<bool, String> {
    match map.get(key) {
        None => Ok(false),
        Some(IniValue::String(value)) if value == "true" || value == "1" => Ok(true),
        Some(IniValue::String(value)) if value == "false" || value == "0" || value.is_empty() => {
            Ok(false)
        }
        _ => Err(format!("invalid {key}")),
    }
}

/// Read the checkpoint and decide whether to extract, scale, assemble or finish.
pub fn next(request: &SegmentRequest) -> Result<Value, String> {
    if request.duration <= 0 || request.segment_duration <= 0 {
        return Err("video and segment durations must be positive".into());
    }
    let bytes = fs::read(&request.path).map_err(|e| format!("video checkpoint read: {e}"))?;
    let map = qt_ini::parse(&bytes, true).map_err(|e| format!("video checkpoint parse: {e}"))?;
    let start = integer(&map, "Progress/StartTime", 0)?;
    let old_duration = integer(&map, "Progress/OLDSegmentDuration", -1)?;
    let last_clip = integer(&map, "Progress/LastVideoClipNo", -1)?;
    let split = boolean(&map, "Progress/isSplitComplete")?;
    let scaled = boolean(&map, "Progress/isScaleComplete")?;
    if start < 0 || start > request.duration || last_clip < -1 || (scaled && !split) {
        return Err("invalid video segment checkpoint".into());
    }
    let done = start == request.duration;
    let length = if done {
        0
    } else if old_duration > 0 {
        old_duration
    } else {
        (request.duration - start).min(request.segment_duration)
    };
    if length > request.duration - start {
        return Err("resumed video segment exceeds remaining duration".into());
    }
    let stage = if done {
        "finished"
    } else if !split {
        "extract"
    } else if !scaled {
        "scale"
    } else {
        "assemble"
    };
    Ok(json!({
        "stage": stage, "start_time": start, "duration": length, "last_clip": last_clip,
        "split_complete": split, "scale_complete": scaled, "old_duration": old_duration,
    }))
}
