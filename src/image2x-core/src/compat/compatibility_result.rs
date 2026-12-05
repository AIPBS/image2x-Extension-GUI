//! Validate completed compatibility outcomes before they reach the UI.
use serde_json::{json, Value};
use std::collections::{BTreeMap, BTreeSet};

const ENGINES: &[&str] = &[
    "waifu",
    "realsr",
    "srmd",
    "realesrgan",
    "realcugan",
    "rife",
    "cain",
    "dain",
    "ifrnet",
];
const UTILITIES: &[&str] = &[
    "apng",
    "ffmpeg",
    "ffprobe",
    "imagemagick",
    "gifsicle",
    "sox",
];
const UNSUPPORTED: &[&str] = &[
    "waifu_fp16",
    "waifu_old",
    "srmd_cuda",
    "caffe_cpu",
    "caffe_gpu",
    "caffe_cudnn",
    "rtx",
    "maxine",
];
const WINDOWS: &[&str] = &[
    "waifu",
    "waifu_old",
    "waifu_fp16",
    "srmd",
    "converter",
    "anime_cpu",
    "anime_gpu",
    "caffe_cpu",
    "caffe_gpu",
    "caffe_cudnn",
    "realsr",
    "srmd_cuda",
    "rife",
    "cain",
    "dain",
    "ffmpeg",
    "ffprobe",
    "imagemagick",
    "gifsicle",
    "sox",
];
const WINDOWS_UNTESTED: &[&str] = &[
    "realesrgan",
    "realesrgan_cpu",
    "realcugan",
    "realcugan_cpu",
    "ifrnet",
    "ifrnet_cpu",
    "rtx",
    "maxine",
    "apng",
];

fn string<'a>(object: &'a Value, key: &str) -> Result<&'a str, String> {
    object[key]
        .as_str()
        .filter(|value| !value.is_empty())
        .ok_or_else(|| format!("incomplete compatibility result: missing {key}"))
}

fn flag(object: &Value, key: &str) -> Result<bool, String> {
    object[key]
        .as_bool()
        .ok_or_else(|| format!("incomplete compatibility result: missing {key}"))
}

fn required(expected: &[&str], values: &BTreeMap<String, Value>) -> Result<(), String> {
    for key in expected {
        if !values.contains_key(*key) {
            return Err(format!("compatibility check not reported: {key}"));
        }
    }
    Ok(())
}

fn insert_unique(map: &mut BTreeMap<String, Value>, key: &str, value: Value) -> Result<(), String> {
    if map.insert(key.to_owned(), value).is_some() {
        Err(format!("duplicate compatibility result: {key}"))
    } else {
        Ok(())
    }
}

fn engine_result(result: &Value) -> Result<Value, String> {
    let gpu = flag(result, "gpu_passed")?;
    let cpu = flag(result, "cpu_passed")?;
    let tested = flag(result, "cpu_tested")?;
    let compatible = flag(result, "compatible")?;
    let gpu_state = string(result, "gpu_state")?;
    let cpu_state = string(result, "cpu_state")?;
    if (!tested && cpu)
        || (!gpu && !tested)
        || compatible != (gpu || cpu)
        || gpu_state != if gpu { "pass" } else { "fail" }
        || cpu_state
            != if !tested {
                "not tested"
            } else if cpu {
                "pass"
            } else {
                "fail"
            }
        || !result["gpu_diagnostic"].is_string()
        || !result["cpu_diagnostic"].is_string()
    {
        return Err("inconsistent compatibility engine result".into());
    }
    Ok(result.clone())
}

pub(crate) fn snapshot(
    events: &[Value],
    done: usize,
    total: usize,
    failed: bool,
    planned_models: &[(String, String)],
) -> Result<Value, String> {
    if failed {
        return Err("compatibility suite failed".into());
    }
    let mut engines = BTreeMap::new();
    let mut utilities = BTreeMap::new();
    let mut proprietary = BTreeMap::new();
    let mut actual_models = BTreeSet::new();
    let mut unsupported = BTreeMap::new();
    let mut windows = BTreeMap::new();
    let mut classic = BTreeMap::new();
    let mut not_tested = BTreeSet::new();
    let mut seen_not_tested = false;
    for event in events {
        match event["kind"].as_str() {
            Some("engine") => {
                let key = string(event, "key")?;
                let name = string(event, "name")?;
                let proprietary_model = flag(event, "proprietary")?;
                let result = engine_result(&event["result"])?;
                if proprietary_model {
                    if !actual_models.insert((key.to_owned(), name.to_owned())) {
                        return Err(format!("duplicate compatibility model: {key}"));
                    }
                    insert_unique(&mut proprietary, name, result)?;
                } else {
                    if !ENGINES.contains(&key) {
                        return Err(format!("unknown compatibility check: {key}"));
                    }
                    insert_unique(&mut engines, key, result)?;
                }
            }
            Some("unavailable") => {
                let key = string(event, "key")?;
                if key != "waifu" || flag(event, "gpu_passed")? || flag(event, "cpu_passed")? {
                    return Err(format!("invalid unavailable compatibility check: {key}"));
                }
                insert_unique(
                    &mut engines,
                    key,
                    json!({"gpu_passed":false, "cpu_passed":false, "cpu_tested":false}),
                )?;
            }
            Some("utility") => {
                let key = string(event, "key")?;
                if !UTILITIES.contains(&key) {
                    return Err(format!("unknown utility check: {key}"));
                }
                insert_unique(&mut utilities, key, Value::Bool(flag(event, "passed")?))?;
            }
            Some("unsupported") => {
                let options = event["options"]
                    .as_array()
                    .ok_or("missing unsupported options")?;
                for option in options {
                    let key = string(option, "key")?;
                    if !UNSUPPORTED.contains(&key)
                        || (flag(option, "passed")?
                            && !matches!(
                                key,
                                "caffe_cpu" | "caffe_gpu" | "caffe_cudnn" | "srmd_cuda"
                            ))
                    {
                        return Err(format!("invalid unsupported option: {key}"));
                    }
                    if matches!(key, "caffe_cpu" | "caffe_gpu" | "caffe_cudnn" | "srmd_cuda")
                        && (!option["tested"].is_boolean()
                            || (option["passed"] == true && option["tested"] != true))
                    {
                        return Err(format!("invalid compatibility test state: {key}"));
                    }
                    string(option, "name")?;
                    string(option, "advice_code")?;
                    insert_unique(&mut unsupported, key, option.clone())?;
                }
            }
            Some("windows") => {
                let key = string(event, "key")?;
                if !WINDOWS.contains(&key) {
                    return Err(format!("unknown compatibility check: {key}"));
                }
                insert_unique(&mut windows, key, Value::Bool(flag(event, "passed")?))?;
            }
            Some("classic") => {
                let key = string(event, "key")?;
                if !["waifu2x-converter", "anime4k"].contains(&key)
                    || !["pass", "fail", "not_tested"].contains(&string(event, "cpu_state")?)
                    || !["pass", "fail", "not_tested"].contains(&string(event, "gpu_state")?)
                    || !event["diagnostic"].is_string()
                {
                    return Err(format!("invalid classic compatibility result: {key}"));
                }
                insert_unique(&mut classic, key, event.clone())?;
            }
            Some("not_tested") => {
                if seen_not_tested {
                    return Err("duplicate not-tested result".into());
                }
                seen_not_tested = true;
                for entry in event["keys"]
                    .as_array()
                    .ok_or("missing not-tested results")?
                {
                    let key = entry
                        .as_str()
                        .filter(|key| WINDOWS_UNTESTED.contains(key))
                        .ok_or("invalid not-tested result")?;
                    if !not_tested.insert(key.to_owned()) {
                        return Err(format!("duplicate not-tested result: {key}"));
                    }
                }
            }
            _ => return Err("invalid compatibility event".into()),
        }
    }
    if cfg!(target_os = "windows") {
        required(WINDOWS, &windows)?;
        for key in WINDOWS_UNTESTED {
            if !not_tested.contains(*key) {
                return Err(format!("not-tested result not reported: {key}"));
            }
        }
    } else if cfg!(target_os = "linux") {
        let expected_models: BTreeSet<_> = planned_models.iter().cloned().collect();
        if expected_models.len() != planned_models.len() || actual_models != expected_models {
            return Err("compatibility model results do not match the plan".into());
        }
        required(ENGINES, &engines)?;
        required(UTILITIES, &utilities)?;
        required(UNSUPPORTED, &unsupported)?;
        required(&["waifu2x-converter", "anime4k"], &classic)?;
    } else {
        return Err("compatibility checks are unavailable on this platform".into());
    }
    if total == 0 || done != total {
        return Err(format!("compatibility suite incomplete: {done}/{total}"));
    }
    Ok(
        json!({"engines":engines, "utilities":utilities, "proprietary":proprietary,
              "unsupported":unsupported, "windows":windows, "not_tested":not_tested, "classic":classic}),
    )
}
