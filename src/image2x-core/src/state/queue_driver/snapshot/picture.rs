//! Apply existing still-image selection policies to raw widget snapshots.

use serde_json::{json, Value};

fn widget<'a>(widgets: &'a Value, name: &str) -> Result<&'a Value, String> {
    widgets
        .get(name)
        .ok_or_else(|| format!("missing picture control: {name}"))
}
fn index(widgets: &Value, name: &str) -> Result<Value, String> {
    Ok(widget(widgets, name)?["index"].clone())
}
fn text(widgets: &Value, name: &str) -> Result<Value, String> {
    Ok(widget(widgets, name)?["text"].clone())
}
fn value(widgets: &Value, name: &str) -> Result<Value, String> {
    Ok(widget(widgets, name)?.clone())
}

pub(super) fn prepare(
    worker: &str,
    snapshot: &Value,
    custom: Option<[i32; 2]>,
) -> Result<Value, String> {
    let choices = &snapshot["choices"];
    let w = &choices["widgets"];
    let reprocess = choices["reprocess"].as_bool().unwrap_or(false);
    let mut outcome = snapshot["finish"].clone();
    if outcome["output_path_enabled"].as_bool() == Some(false) {
        outcome["output_directory"] = Value::Null;
    }
    if worker == "realcugan-ncnn-vulkan-image" {
        let mut job = choices.clone();
        let multi = job["multi_gpu"].as_bool().unwrap_or(false);
        job["type"] = json!("real_image");
        job["engine"] = json!("realcugan-ncnn-vulkan");
        job["alpha"] =
            json!(reprocess || job["always_preprocess_alpha"].as_bool().unwrap_or(false));
        job["check_alpha"] = json!(!reprocess);
        job["custom"] = json!(custom);
        job["outcome"] = outcome;
        job["devices"] = snapshot["devices"]["realcugan"].clone();
        if !multi {
            job["gpu_ids"] = Value::Null;
        }
        return Ok(job);
    }
    let mut job = json!({
        "outcome": outcome, "custom": custom,
        "preprocess": value(w, "checkBox_PreProcessImage")?,
        "alpha": reprocess || widget(w, "checkBox_AlwaysPreProcessAlphaPNG")?.as_bool().unwrap_or(false),
        "scale": value(w, "doubleSpinBox_ScaleRatio_image")?,
        "denoise": value(w, "spinBox_DenoiseLevel_image")?,
        "configured_retry_count": value(w, "spinBox_retry")?,
        "force_retry_count": choices["forced_retry"],
        "timeout_ms": 120000, "aspect": choices["aspect_mode"],
        "format": text(w, "comboBox_ImageSaveFormat")?,
        "quality": value(w, "spinBox_ImageQualityLevel")?,
        "auto_alpha": value(w, "checkBox_AutoDetectAlphaChannel")?,
        "check_alpha": !reprocess
    });
    let device_choices: crate::engines::still::device_choices::Choices =
        serde_json::from_value(choices["device_choices"].clone()).map_err(|e| e.to_string())?;
    let device = crate::engines::still::device_choices::plan(&device_choices);
    match worker {
        "waifu2x-ncnn-vulkan-image" => {
            job["type"] = json!("waifu2x_image");
            job["action"] = json!("run");
            job["model_index"] = index(w, "comboBox_model_vulkan")?;
            job["style_index"] = index(w, "comboBox_ImageStyle")?;
            job["version_index"] = index(w, "comboBox_version_Waifu2xNCNNVulkan")?;
            job["tta"] = value(w, "checkBox_TTA_vulkan")?;
            job["multi_gpu"] = value(w, "checkBox_MultiGPU_Waifu2xNCNNVulkan")?;
            job["gpu"] = text(w, "comboBox_GPUID")?;
            job["tile"] = value(w, "spinBox_TileSize")?;
            job["devices"] = if job["multi_gpu"].as_bool() == Some(true) {
                snapshot["devices"]["waifu2x"].clone()
            } else {
                json!([])
            };
            job["reprocess"] = json!(reprocess);
        }
        "realsr-ncnn-vulkan-image" => {
            job["type"] = json!("real_image");
            job["engine"] = json!("realsr-ncnn-vulkan");
            job["denoise"] = json!(0);
            job["variant"] = index(w, "comboBox_Model_RealsrNCNNVulkan")?;
            job["always_use_2x"] = json!(false);
            job["tta"] = value(w, "checkBox_TTA_RealsrNCNNVulkan")?;
            job["multi_gpu"] = value(w, "checkBox_MultiGPU_RealsrNcnnVulkan")?;
            job["gpu"] = text(w, "comboBox_GPUID_RealsrNCNNVulkan")?;
            job["tile"] = json!(widget(w, "spinBox_TileSize_RealsrNCNNVulkan")?
                .as_i64()
                .unwrap_or(0)
                .to_string());
            job["devices"] = if job["multi_gpu"].as_bool() == Some(true) {
                snapshot["devices"]["realsr"].clone()
            } else {
                json!([])
            };
        }
        "realesrgan-ncnn-vulkan-image" => {
            job["type"] = json!("realesrgan_full_job");
            job["alpha"] = value(w, "checkBox_AlwaysPreProcessAlphaPNG")?;
            job["style_index"] = index(w, "comboBox_ImageStyle_RealESRGAN")?;
            job["anime_model_index"] = index(w, "comboBox_Model_2D_RealESRGAN")?;
            job["photo_model_index"] = index(w, "comboBox_Model_3D_RealESRGAN")?;
            job["tta"] = value(w, "checkBox_TTA_RealESRGAN")?;
            job["gpu"] = text(w, "comboBox_GPUID_RealESRGAN")?;
            job["tile"] = value(w, "spinBox_TileSize_RealESRGAN")?;
            job["devices"] = if job["tta"].as_bool() == Some(true) {
                snapshot["devices"]["realesrgan"].clone()
            } else {
                json!([])
            };
            job["reprocessing"] = json!(reprocess);
        }
        "anime4k-image" | "waifu2x-converter-image" => {
            anime::fill(worker, w, snapshot, &device, &mut job)?;
        }
        "srmd-ncnn-vulkan-image" | "srmd-cuda-image" | "waifu2x-caffe-image" => {
            srmd::fill(worker, w, snapshot, &device, &mut job)?;
        }
        _ => return Err("unknown still-image worker".into()),
    }
    Ok(job)
}

mod anime;
mod srmd;
