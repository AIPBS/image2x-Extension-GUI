//! Shared still-image engine slot settings.

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Deserialize, Debug)]
pub struct Choices {
    engine: String,
    srmd_tta: bool,
    caffe_tta: bool,
    srmd_gpu: String,
    srmd_tile: i64,
    srmd_multi: bool,
}

pub fn plan(choices: &Choices) -> Result<Value, String> {
    let table = crate::engines::widget_policy::table();
    let capability = table["capabilities"]["image"].get(&choices.engine)
        .ok_or("unknown still engine")?;
    let tta = match capability["tta"].as_str() {
        Some("checkBox_TTA_srmd") => choices.srmd_tta,
        Some("checkBox_TTA_Waifu2xCaffe") => choices.caffe_tta,
        _ => false,
    };
    let gpu = if capability["device"].is_string() {
        json!(choices.srmd_gpu)
    } else {
        Value::Null
    };
    let tile = if capability["tile"].is_string() { choices.srmd_tile } else { 0 };
    Ok(json!({
        "tta": tta, "gpu": gpu, "tile": tile,
        "multi_gpu": capability["per_pass_devices"].as_bool().unwrap_or(false) && choices.srmd_multi,
        "caffe_settings": capability["caffe_settings"].as_bool().unwrap_or(false),
    }))
}
