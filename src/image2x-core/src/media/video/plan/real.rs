// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Whole-video RealSR, Real-ESRGAN and Real-CUGAN request planning.

use serde::Deserialize;
use serde_json::{json, Map, Value};

use super::completion::Completion;
use super::upscale::{enabled_devices, Device};
use super::{InterpolationInput, Rejection};
use crate::runtime::engine_identity::{self, Workload};

/// The real-engine widgets in their raw UI form.
#[derive(Debug, Deserialize)]
pub struct RealPlan {
    pub engine_index: i64,
    pub scale: f64,
    pub threads: u32,
    pub custom: bool,
    pub custom_width: i64,
    pub custom_height: i64,
    pub aspect_mode: i64,
    pub denoise: i64,
    pub realsr_model: i64,
    pub realsr_gpu: String,
    pub realsr_tile: u32,
    pub realsr_tta: bool,
    pub realsr_multi: bool,
    #[serde(deserialize_with = "super::style_2d")]
    pub realesrgan_style_2d: bool,
    pub realesrgan_model_2d: String,
    pub realesrgan_model_3d: String,
    pub realesrgan_gpu: String,
    pub realesrgan_tile: u32,
    pub realesrgan_tta: bool,
    #[serde(default)]
    pub realcugan_variant: i64,
    #[serde(default)]
    pub realcugan_denoise: i64,
    #[serde(default)]
    pub realcugan_gpu: String,
    #[serde(default)]
    pub realcugan_tile: u32,
    #[serde(default)]
    pub realcugan_tta: bool,
    #[serde(default)]
    pub realcugan_always_use_2x: bool,
    #[serde(default)]
    pub devices_realsr: Vec<Device>,
    #[serde(default)]
    pub devices_realesrgan: Vec<Device>,
    #[serde(default)]
    pub interpolation: Option<InterpolationInput>,
    pub completion: Completion,
}

pub(crate) fn plan(request: &RealPlan) -> Result<Value, Rejection> {
    let selector = engine_identity::select(
        Workload::Video,
        usize::try_from(request.engine_index).map_err(|_| "engine")?,
    )
    .ok_or("engine")?;
    if crate::runtime::definition(selector.engine).is_none() {
        return Err("engine");
    }
    let (model, gpu, tile, tta, multi, denoise) = match request.engine_index {
        5 => (
            if request.realsr_model == 0 {
                "realsr-df2k-jpeg".to_owned()
            } else {
                "realsr-df2k".to_owned()
            },
            request.realsr_gpu.clone(),
            request.realsr_tile,
            request.realsr_tta,
            request.realsr_multi,
            0,
        ),
        7 => (
            if request.realesrgan_style_2d {
                request.realesrgan_model_2d.clone()
            } else {
                request.realesrgan_model_3d.clone()
            },
            request.realesrgan_gpu.clone(),
            request.realesrgan_tile,
            request.realesrgan_tta,
            request.realesrgan_tta,
            request.denoise,
        ),
        8 => (
            match request.realcugan_variant {
                0 => "models-se".to_owned(),
                1 => "models-pro".to_owned(),
                2 => "models-nose".to_owned(),
                _ => return Err("engine"),
            },
            request.realcugan_gpu.clone(),
            request.realcugan_tile,
            request.realcugan_tta,
            false,
            request.realcugan_denoise,
        ),
        _ => return Err("engine"),
    };

    let devices = if multi {
        let rows: &[Device] = if request.engine_index == 5 {
            &request.devices_realsr
        } else {
            &request.devices_realesrgan
        };
        enabled_devices(rows)?
    } else {
        Vec::new()
    };
    let completion = request.completion.plan();

    let mut body = Map::new();
    body.insert("engine".into(), selector.engine.into());
    body.insert(
        "settings".into(),
        json!({
            "model": model,
            "gpu": if gpu == "auto" { Value::Null } else { json!(gpu) },
            "tile": tile,
            "threads": format!("{}:{}:{}", request.threads, request.threads, request.threads),
            "tta": tta,
            "gpu_on_demand": multi,
            "always_use_2x": request.engine_index == 8 && request.realcugan_always_use_2x,
        }),
    );
    body.insert("requested_scale".into(), json!(request.scale));
    body.insert(
        "gpu_devices".into(),
        if multi { json!(devices) } else { Value::Null },
    );
    body.insert(
        "gpu_threads".into(),
        if multi {
            json!(request.threads)
        } else {
            Value::Null
        },
    );
    body.insert(
        "custom_width".into(),
        if request.custom {
            json!(request.custom_width)
        } else {
            Value::Null
        },
    );
    body.insert(
        "custom_height".into(),
        if request.custom {
            json!(request.custom_height)
        } else {
            Value::Null
        },
    );
    body.insert(
        "aspect".into(),
        match request.aspect_mode {
            0 => "ignore",
            1 => "fit",
            _ => "expand",
        }
        .into(),
    );
    body.insert("denoise".into(), json!(denoise));
    body.insert("retry_count".into(), json!(completion.retry_count));
    body.insert("bitrate_kbps".into(), json!(completion.bitrate_kbps));
    body.insert("segment_enabled".into(), json!(completion.segment_enabled));
    body.insert("segment_duration".into(), json!(completion.segment_seconds));
    body.insert("options".into(), json!([]));
    body.insert("output_settings".into(), completion.output_settings);
    body.insert("audio_denoise".into(), completion.denoise_level);
    body.insert("keep_cache".into(), json!(completion.keep_cache));
    body.insert("conversion".into(), completion.conversion);
    body.insert(
        "finish".into(),
        json!({
            "delete_original": completion.delete_original,
            "replace_original": completion.replace_original,
            "trash_original": completion.trash_original,
            "trash_replaced": completion.trash_replaced,
            "output_directory": completion.output_directory,
            "keep_name": completion.keep_name,
            "keep_parent": completion.keep_parent,
            "overwrite": completion.overwrite,
        }),
    );
    if let Some(input) = request.interpolation.as_ref() {
        let settings = input.settings()?;
        if let Some(settings) = settings {
            body.insert("interpolation".into(), settings);
            body.insert("queue_row".into(), json!(input.queue_row));
        }
    }
    Ok(Value::Object(body))
}

#[cfg(test)]
mod tests {
    use super::{plan, RealPlan};
    use serde_json::{json, Value};

    fn values(engine_index: i64) -> Value {
        let completion = json!({
            "video_settings": true, "ignore_frame_rate_mode": false,
            "video_copy": false, "audio_copy": false,
            "video_bitrate": 5000, "video_bitrate_2mp4": 3000, "audio_bitrate_2mp4": 128,
            "extra_2mp4": [], "video_encoder": ["libx264"], "audio_encoder": [],
            "audio_bitrate_kbps": 96, "pixel_format": [], "extra_output": [],
            "audio_denoise": true, "audio_denoise_level": 0.25,
            "keep_cache": true, "segment": true, "segment_duration": 30,
            "delete_original": true, "replace_original": false,
            "trash_original": true, "trash_replaced": false,
            "output_path": true, "output_directory": "/out", "keep_name": true,
            "keep_parent": false, "overwrite": true,
            "requested_retry": 3, "forced_retry": 0
        });
        json!({
            "engine_index": engine_index, "scale": 4.0, "threads": 6,
            "custom": false, "custom_width": 0, "custom_height": 0, "aspect_mode": 2,
            "denoise": 2,
            "realsr_model": 1, "realsr_gpu": "0", "realsr_tile": 128,
            "realsr_tta": false, "realsr_multi": false,
            "realesrgan_style_2d": false, "realesrgan_model_2d": "2d",
            "realesrgan_model_3d": "3d", "realesrgan_gpu": "auto",
            "realesrgan_tile": 64, "realesrgan_tta": true,
            "realcugan_variant": 1, "realcugan_denoise": 3,
            "realcugan_gpu": "1", "realcugan_tile": 96,
            "realcugan_tta": true, "realcugan_always_use_2x": true,
            "devices_realsr": [], "devices_realesrgan": [],
            "completion": completion
        })
    }

    fn plan_at(engine_index: i64) -> Result<Value, &'static str> {
        let request: RealPlan = serde_json::from_value(values(engine_index)).expect("values");
        plan(&request)
    }

    #[test]
    fn maps_realsr_and_realesrgan_models_and_threads() {
        let realsr = plan_at(5).expect("realsr plan");
        assert_eq!(realsr["engine"], "realsr-ncnn-vulkan");
        assert_eq!(realsr["settings"]["model"], "realsr-df2k");
        assert_eq!(realsr["settings"]["threads"], "6:6:6");
        assert_eq!(realsr["settings"]["gpu"], json!("0"));
        assert_eq!(realsr["denoise"], json!(0));
        assert_eq!(realsr["aspect"], json!("expand"));
        assert_eq!(realsr["custom_width"], Value::Null);
        assert_eq!(realsr["gpu_devices"], Value::Null);
        assert_eq!(realsr["segment_enabled"], json!(true));
        assert_eq!(realsr["segment_duration"], json!(30));
        assert_eq!(realsr["retry_count"], json!(2));
        assert_eq!(realsr["finish"]["output_directory"], json!("/out"));

        let realesrgan = plan_at(7).expect("realesrgan plan");
        assert_eq!(realesrgan["settings"]["model"], "3d");
        assert_eq!(realesrgan["settings"]["gpu"], Value::Null);
        assert_eq!(realesrgan["settings"]["tta"], json!(true));
        assert_eq!(realesrgan["settings"]["gpu_on_demand"], json!(true));
        assert_eq!(realesrgan["denoise"], json!(2));
    }

    #[test]
    fn maps_realcugan_variant_denoise_and_options() {
        let realcugan = plan_at(8).expect("realcugan plan");
        assert_eq!(realcugan["engine"], "realcugan-ncnn-vulkan");
        assert_eq!(realcugan["settings"]["model"], "models-pro");
        assert_eq!(realcugan["settings"]["gpu"], json!("1"));
        assert_eq!(realcugan["settings"]["tile"], json!(96));
        assert_eq!(realcugan["settings"]["tta"], json!(true));
        assert_eq!(realcugan["settings"]["gpu_on_demand"], json!(false));
        assert_eq!(realcugan["settings"]["always_use_2x"], json!(true));
        assert_eq!(realcugan["denoise"], json!(3));
    }

    #[test]
    fn refuses_unknown_engines() {
        assert_eq!(plan_at(0), Err("engine"));
        assert_eq!(plan_at(9), Err("engine"));
    }

    #[test]
    fn interpolates_only_when_the_job_enables_it() {
        let mut planned: RealPlan = serde_json::from_value(values(8)).expect("values");
        assert!(plan(&planned)
            .expect("realcugan plan")
            .get("interpolation")
            .is_none());
        planned.interpolation = Some(
            serde_json::from_value(json!({
                "enabled": true, "queue_row": 1,
                "values": {
                    "engine_index": 3, "model_ifrnet": "IFRNet_Vimeo90K", "model_vfi": "",
                    "multi_gpu": false, "gpu_ids": "", "gpu": "0",
                    "fps_multiple": 4, "after_scale": true, "tta": true, "uhd": false,
                    "multi_thread": true, "threads": 2, "auto_adjust_threads": true,
                    "tile": 32, "attempts": 2
                }
            }))
            .expect("interpolation input"),
        );
        let applied = plan(&planned).expect("realcugan plan");
        assert_eq!(applied["interpolation"]["engine"], "ifrnet-ncnn-vulkan");
        assert_eq!(applied["queue_row"], json!(1));
        planned.interpolation = Some(
            serde_json::from_value(json!({"enabled": false})).expect("disabled interpolation"),
        );
        assert!(plan(&planned)
            .expect("realcugan plan")
            .get("queue_row")
            .is_none());
    }
}
