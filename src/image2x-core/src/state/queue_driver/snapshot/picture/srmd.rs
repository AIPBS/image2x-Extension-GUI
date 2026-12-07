//! SRMD and Caffe still-picture selection from raw controls.

use serde_json::{json, Value};

use super::{index, text, value};

pub(super) fn fill(
    worker: &str,
    w: &Value,
    snapshot: &Value,
    device: &Value,
    job: &mut Value,
) -> Result<(), String> {
    let engine = worker
        .strip_suffix("-image")
        .ok_or("invalid still engine")?;
    let slot: crate::engines::still::slot_choices::Choices = serde_json::from_value(json!({
        "engine": engine, "srmd_tta": value(w, "checkBox_TTA_srmd")?,
        "caffe_tta": value(w, "checkBox_TTA_Waifu2xCaffe")?,
        "srmd_gpu": text(w, "comboBox_GPUID_srmd")?,
        "srmd_tile": value(w, "spinBox_TileSize_srmd")?,
        "srmd_multi": value(w, "checkBox_MultiGPU_SrmdNCNNVulkan")?
    }))
    .map_err(|e| e.to_string())?;
    let slot = crate::engines::still::slot_choices::plan(&slot)?;
    job["type"] = json!("srmd_image");
    job["engine"] = json!(engine);
    for name in ["tta", "gpu", "tile", "multi_gpu"] {
        job[name] = slot[name].clone();
    }
    job["devices"] = if slot["multi_gpu"].as_bool() == Some(true) {
        snapshot["devices"]["srmd"].clone()
    } else {
        json!([])
    };
    if slot["caffe_settings"].as_bool() == Some(true) {
        let caffe = &device["caffe"]["settings"];
        if !caffe.is_object() {
            return Err("Invalid Caffe GPU settings.".into());
        }
        let selection: crate::engines::still::caffe::StillSelection =
            serde_json::from_value(json!({
                "style_index": index(w, "comboBox_ImageStyle_Waifu2xCaffe")?,
                "model_2d_index": index(w, "comboBox_Model_2D_Waifu2xCaffe")?,
                "model_3d_index": index(w, "comboBox_Model_3D_Waifu2xCaffe")?,
                "process_index": index(w, "comboBox_ProcessMode_Waifu2xCaffe")?
            }))
            .map_err(|e| e.to_string())?;
        let selected = crate::engines::still::caffe::still_selection(&selection)
            .map_err(|_| "Invalid Caffe model or processor.".to_owned())?;
        job["caffe_model"] = json!(selected.model);
        job["caffe_process"] = json!(selected.process);
        for field in ["gpu", "batch", "crop", "devices"] {
            job[format!("caffe_{field}").as_str()] = caffe[field].clone();
        }
    }
    Ok(())
}
