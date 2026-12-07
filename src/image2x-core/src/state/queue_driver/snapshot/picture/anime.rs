//! Anime4K and Converter choices for a still-picture job.

use serde_json::{json, Value};

use super::{text, value};

pub(super) fn fill(
    worker: &str,
    w: &Value,
    snapshot: &Value,
    device: &Value,
    job: &mut Value,
) -> Result<(), String> {
    job["type"] = json!("anime4k_still");
    if worker == "waifu2x-converter-image" {
        let multi = value(w, "checkBox_MultiGPU_Waifu2xConverter")?
            .as_bool()
            .unwrap_or(false);
        let processor = text(w, "comboBox_TargetProcessor_converter")?;
        let processor = processor.as_str().unwrap_or("");
        let parsed = if multi || processor == "auto" {
            Value::Null
        } else {
            json!(processor
                .trim()
                .parse::<u32>()
                .map_err(|_| "Invalid Converter processor.")?)
        };
        let mut rows = snapshot["devices"]["converter"].clone();
        if multi {
            let devices =
                serde_json::from_value(rows).map_err(|e| format!("Converter devices: {e}"))?;
            let result = crate::engines::still::devices::control_request(
                crate::engines::still::devices::Request::Converter { devices },
            )?;
            if result.notice != "none" {
                return Err(match result.notice {
                    "invalid_tile" => "Invalid Converter block size.",
                    "invalid_device" => "Invalid Converter processor.",
                    _ => "No Converter processor is enabled.",
                }
                .into());
            }
            rows = serde_json::to_value(result.devices).map_err(|e| e.to_string())?;
        }
        job["devices"] = if multi { rows } else { json!([]) };
        job["allocate_gpu"] = json!(multi);
        job["settings"] = json!({
            "processor": parsed, "block_size": value(w, "spinBox_BlockSize_converter")?,
            "disable_gpu": value(w, "checkBox_DisableGPU_converter")?,
            "force_opencl": value(w, "checkBox_ForceOpenCL_converter")?,
            "tta": value(w, "checkBox_TTA_converter")?
        });
        return Ok(());
    }
    job["allocate_gpu"] = device["anime_allocate_gpu"].clone();
    job["devices"] = device["anime_still"].clone();
    job["settings"] = json!({
        "fast_mode": value(w, "checkBox_FastMode_Anime4K")?,
        "gpu_mode": value(w, "checkBox_GPUMode_Anime4K")?,
        "gpgpu_model": text(w, "comboBox_GPGPUModel_A4k")?,
        "opencl_parallel_io": value(w, "checkBox_OpenCLParallelIO_A4k")?,
        "opencl_command_queues": value(w, "spinBox_OpenCLCommandQueues_A4k")?,
        "acnet": value(w, "checkBox_ACNet_Anime4K")?,
        "hdn_mode": value(w, "checkBox_HDNMode_Anime4k")?,
        "passes": value(w, "spinBox_Passes_Anime4K")?,
        "push_color_count": value(w, "spinBox_PushColorCount_Anime4K")?,
        "push_color_strength": value(w, "doubleSpinBox_PushColorStrength_Anime4K")?,
        "push_gradient_strength": value(w, "doubleSpinBox_PushGradientStrength_Anime4K")?
    });
    for (key, suffix) in [("pre", "Pre"), ("post", "Post")] {
        let enabled = format!("checkBox_Enable{suffix}Processing_Anime4k");
        let names = [
            "MedianBlur",
            "MeanBlur",
            "CASSharping",
            "GaussianBlurWeak",
            "GaussianBlur",
            "BilateralFilter",
            "BilateralFilterFaster",
        ];
        let flags = names
            .iter()
            .map(|name| value(w, &format!("checkBox_{name}_{suffix}_Anime4k")))
            .collect::<Result<Vec<_>, _>>()?;
        job[format!("{key}_filter_enabled").as_str()] = value(w, &enabled)?;
        job[format!("{key}_filter_flags").as_str()] = json!(flags);
    }
    Ok(())
}
