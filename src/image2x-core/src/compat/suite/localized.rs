//! Structured report rows; wording is translated by the presentation.
use serde_json::{json, Value};

fn outcome(passed: bool) -> &'static str {
    if passed {
        "yes"
    } else {
        "no"
    }
}

pub(crate) fn lines(events: &[Value]) -> (Vec<Value>, Vec<Value>) {
    let mut summary = vec![json!({"kind":"summary_heading"})];
    let mut details = vec![json!({"kind":"details_heading"}), json!({"kind":"blank"})];
    for event in events {
        let kind = event["kind"].as_str().unwrap_or("");
        if kind == "engine" && !event["proprietary"].as_bool().unwrap_or(false) {
            let name = event["name"].as_str().unwrap_or("");
            let key = event["key"].as_str().unwrap_or("");
            let result = &event["result"];
            let gpu = result["gpu_passed"].as_bool().unwrap_or(false);
            let cpu = result["cpu_passed"].as_bool().unwrap_or(false);
            let tested = result["cpu_tested"].as_bool().unwrap_or(false);
            let cpu_status = if tested { outcome(cpu) } else { "not_tested" };
            summary.push(json!({"kind":"summary", "name":name, "status":outcome(gpu)}));
            summary.push(json!({"kind":"summary_cpu", "name":name, "status":cpu_status}));
            details.push(json!({"kind":"gpu", "name":name, "status":outcome(gpu)}));
            details.push(json!({"kind":"cpu", "name":name, "status":cpu_status}));
            if !gpu && !cpu {
                details.push(
                    json!({"kind":"advice", "code":crate::compat::policy::engine_advice(key)}),
                );
            }
        } else if kind == "classic" {
            let name = if event["key"] == "anime4k" {
                "Anime4K"
            } else {
                "waifu2x-converter"
            };
            let status = |key: &str| match event[key].as_str() {
                Some("pass") => "yes",
                Some("fail") => "no",
                _ => "not_tested",
            };
            let gpu = status("gpu_state");
            let cpu = status("cpu_state");
            summary.push(json!({"kind":"summary", "name":name, "status":gpu}));
            summary.push(json!({"kind":"summary_cpu", "name":name, "status":cpu}));
            details.push(json!({"kind":"gpu", "name":name, "status":gpu}));
            details.push(json!({"kind":"cpu", "name":name, "status":cpu}));
        } else if kind == "utility" {
            let key = event["key"].as_str().unwrap_or("");
            let name = match key {
                "apng" => "APNG Tools",
                "ffmpeg" => "FFmpeg",
                "ffprobe" => "FFprobe",
                "imagemagick" => "ImageMagick",
                "gifsicle" => "Gifsicle",
                "sox" => "SoX",
                _ => key,
            };
            let passed = event["passed"].as_bool().unwrap_or(false);
            summary.push(json!({"kind":"summary", "name":name, "status":outcome(passed)}));
            details.push(json!({"kind":"single", "name":name, "status":outcome(passed)}));
            if !passed {
                details.push(
                    json!({"kind":"advice", "code":"utility", "policy":event["guidance_policy"]}),
                );
            }
        } else if kind == "unavailable" {
            let name = event["name"].as_str().unwrap_or("");
            summary.push(json!({"kind":"summary", "name":name, "status":"no"}));
            summary.push(json!({"kind":"summary_cpu", "name":name, "status":"not_tested"}));
            details.push(json!({"kind":"gpu", "name":name, "status":"no"}));
            details.push(json!({"kind":"cpu", "name":name, "status":"not_tested"}));
            details.push(json!({"kind":"advice", "code":"bundled_runtime"}));
        } else if kind == "unsupported" {
            if let Some(options) = event["options"].as_array() {
                for option in options {
                    let passed = option["passed"].as_bool().unwrap_or(false);
                    let tested = option["tested"].as_bool().unwrap_or(true);
                    let status = if !tested {
                        "not_tested"
                    } else if passed {
                        "yes"
                    } else {
                        "no"
                    };
                    summary.push(json!({"kind":"summary", "name":option["name"], "status":status}));
                    details.push(json!({"kind":"single", "name":option["name"], "status":status}));
                    if !passed {
                        details.push(json!({"kind":"advice", "code":option["advice_code"]}));
                    }
                }
            }
        }
    }
    (summary, details)
}
