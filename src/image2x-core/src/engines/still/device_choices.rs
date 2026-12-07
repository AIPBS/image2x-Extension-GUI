//! Processing-time interpretation of Anime4K and Caffe device widgets.

use std::collections::HashSet;

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Debug, Deserialize)]
pub struct Choices {
    anime_device_text: String,
    anime_gpu_mode: bool,
    anime_specify_gpu: bool,
    caffe_device_text: String,
    caffe_process_index: i32,
    caffe_multi: bool,
    caffe_gpu: i64,
    caffe_batch: i64,
    caffe_crop: i64,
}

fn number(text: &str) -> Result<u32, &'static str> {
    text.trim().parse().map_err(|_| "invalid_device")
}

fn anime(request: &Choices) -> Result<Value, &'static str> {
    if !request.anime_gpu_mode || !request.anime_specify_gpu {
        return Ok(json!({"gpu_on_demand": false}));
    }
    let text = request.anime_device_text.trim().replace([' ', '\u{3000}'], "");
    let mut seen = HashSet::new();
    let mut devices = Vec::new();
    for entry in text.split(':').filter(|entry| !entry.is_empty()) {
        let nonempty: Vec<&str> = entry.split(',').filter(|part| !part.is_empty()).collect();
        if nonempty.len() != 2 {
            return Err("invalid_device");
        }
        number(nonempty[0])?;
        number(nonempty[1])?;
        if seen.insert(entry) {
            // Qt validated nonempty fields, then read the original positions.
            let mut original = entry.split(',');
            let platform = number(original.next().unwrap_or("")).unwrap_or(0);
            let device = number(original.next().unwrap_or("")).unwrap_or(0);
            devices.push(json!({"id": platform.to_string(), "tile": device}));
        }
    }
    if devices.is_empty() {
        return Err("invalid_device");
    }
    Ok(json!({"devices": devices, "gpu_on_demand": false}))
}

/// Video historically requires exactly two comma-separated fields per pair.
pub(crate) fn anime_video(text: &str) -> Result<Vec<Value>, &'static str> {
    let normalized = text.trim().replace([' ', '\u{3000}'], "");
    let mut seen = HashSet::new();
    let mut devices = Vec::new();
    for entry in normalized.split(':').filter(|entry| !entry.is_empty()) {
        if !seen.insert(entry) {
            continue;
        }
        let pair: Vec<&str> = entry.split(',').collect();
        if pair.len() != 2 {
            return Err("anime");
        }
        let platform = pair[0].parse::<u32>().map_err(|_| "anime")?;
        let device = pair[1].parse::<u32>().map_err(|_| "anime")?;
        devices.push(json!({"id": platform.to_string(), "tile": device}));
    }
    Ok(devices)
}

fn caffe(request: &Choices) -> Result<Value, &'static str> {
    let mode = match request.caffe_process_index {
        0 => "cpu",
        1 => "gpu",
        2 => "cudnn",
        _ => return Err("invalid_process"),
    };
    let mut devices = Vec::new();
    if request.caffe_multi {
        if mode == "cpu" {
            return Err("invalid_process");
        }
        let text = request.caffe_device_text.replace('：', ":").replace('，', ",")
            .replace([' ', '\u{3000}'], "");
        let mut seen = HashSet::new();
        for entry in text.split(':').filter(|entry| !entry.is_empty()) {
            if !seen.insert(entry) {
                continue;
            }
            let fields: Vec<&str> = entry.split(',').collect();
            if fields.len() != 3 {
                return Err("invalid_device");
            }
            let gpu = number(fields[0])?;
            let batch = number(fields[1])?;
            let crop = number(fields[2])?;
            if batch == 0 || crop == 0 {
                return Err("invalid_device");
            }
            devices.push(json!({"gpu": gpu, "batch": batch, "crop": crop}));
        }
        if devices.is_empty() {
            return Err("invalid_device");
        }
    }
    Ok(json!({"process": mode, "gpu": request.caffe_gpu,
        "batch": request.caffe_batch, "crop": request.caffe_crop, "devices": devices}))
}

fn outcome(result: Result<Value, &'static str>) -> Value {
    match result {
        Ok(settings) => json!({"settings": settings}),
        Err(rejection) => json!({"rejection": rejection}),
    }
}

/// Each independent result only refuses the engine whose inputs are invalid.
pub fn plan(request: &Choices) -> Value {
    let still_devices = crate::engines::still::anime4k::devices::parse(&request.anime_device_text);
    json!({
        "anime": outcome(anime(request)),
        "anime_still": still_devices.devices,
        "anime_allocate_gpu": request.anime_gpu_mode && request.anime_specify_gpu,
        "caffe": outcome(caffe(request))
    })
}

/// Interpret the existing Caffe verification display without changing editor text.
pub(crate) fn verify_caffe(text: &str) -> Value {
    let text = text.trim().replace([' ', '\u{3000}'], "");
    let mut seen = HashSet::new();
    let rows: Vec<Value> = text.split(':')
        .filter(|entry| !entry.is_empty() && seen.insert(*entry))
        .map(|entry| {
            let fields: Vec<&str> = entry.split(',').filter(|field| !field.is_empty()).collect();
            if fields.len() == 3 {
                json!({"id": fields[0].trim(), "batch": fields[1].trim(), "split": fields[2].trim()})
            } else {
                json!({"error": entry})
            }
        }).collect();
    json!({"rows": rows})
}

#[cfg(test)]
mod verification_tests {
    use super::verify_caffe;
    use serde_json::json;

    #[test]
    fn keeps_display_order_and_reports_malformed_entries() {
        assert_eq!(verify_caffe("0,1,2:0,1,2:bad::,3,4,5,")["rows"], json!([
            {"id":"0", "batch":"1", "split":"2"},
            {"error":"bad"},
            {"id":"3", "batch":"4", "split":"5"}
        ]));
        assert_eq!(verify_caffe(" : ")["rows"], json!([]));
    }
}
