// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Whole-video Waifu2x, Converter, Anime4K, SRMD and Caffe request planning.

use serde::Deserialize;
use serde_json::{json, Map, Value};

use super::completion::Completion;
use super::{InterpolationInput, Rejection};
use crate::runtime::engine_identity::{self, Workload};

const MODELS_2D: [&str; 7] = [
    "anime_style_art",
    "anime_style_art_rgb",
    "cunet",
    "photo",
    "upconv_7_anime_style_art_rgb",
    "upconv_7_photo",
    "upresnet10",
];
const MODELS_3D: [&str; 2] = ["upconv_7_photo", "photo"];

/// One multi-GPU widget row, in the order the user enabled it.
#[derive(Debug, Deserialize)]
pub struct Device {
    pub id: String,
    pub tile: String,
    pub enabled: bool,
}

/// The upscale widgets in their raw UI form.
#[derive(Debug, Deserialize)]
pub struct UpscalePlan {
    pub engine_index: i64,
    pub scale: f64,
    pub denoise: i64,
    pub threads: u32,
    pub custom: bool,
    pub custom_width: i64,
    pub custom_height: i64,
    pub aspect_mode: i64,
    pub style_2d: bool,
    pub model_2d: i64,
    pub model_3d: i64,
    pub process_mode: i64,
    #[serde(default)]
    pub caffe: Value,
    #[serde(default)]
    pub anime: Value,
    #[serde(default)]
    pub anime_devices: String,
    pub waifu_variant: i64,
    pub waifu_style: i64,
    pub waifu_version: i64,
    pub multi_waifu: bool,
    pub multi_converter: bool,
    pub multi_srmd: bool,
    pub gpu_waifu: String,
    pub gpu_converter: String,
    pub gpu_srmd: String,
    pub tile_waifu: u32,
    pub tile_converter: u32,
    pub tile_srmd: u32,
    pub tta_caffe: bool,
    pub tta_waifu: bool,
    pub tta_converter: bool,
    pub tta_srmd: bool,
    pub converter_disable_gpu: bool,
    pub converter_force_opencl: bool,
    #[serde(default)]
    pub devices_waifu: Vec<Device>,
    #[serde(default)]
    pub devices_converter: Vec<Device>,
    #[serde(default)]
    pub devices_srmd: Vec<Device>,
    #[serde(default)]
    pub interpolation: Option<InterpolationInput>,
    pub completion: Completion,
}

/// "platform,device" pairs, deduplicated in the order the user typed them.
fn anime_devices(text: &str) -> Result<Vec<Value>, Rejection> {
    let normalized = text.trim().replace([' ', '　'], "");
    let mut entries: Vec<&str> = Vec::new();
    for entry in normalized.split(':').filter(|entry| !entry.is_empty()) {
        if !entries.contains(&entry) {
            entries.push(entry);
        }
    }
    let mut devices = Vec::with_capacity(entries.len());
    for entry in entries {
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

/// Enabled rows of one engine; every row must carry an ID and a numeric tile.
pub(super) fn enabled_devices(rows: &[Device]) -> Result<Vec<Value>, Rejection> {
    let mut devices = Vec::new();
    for row in rows.iter().filter(|row| row.enabled) {
        let tile = row.tile.trim().parse::<u32>().map_err(|_| "gpu")?;
        if row.id.is_empty() {
            return Err("gpu");
        }
        devices.push(json!({"id": row.id, "tile": tile}));
    }
    Ok(devices)
}

pub(crate) fn plan(request: &UpscalePlan) -> Result<Value, Rejection> {
    let index = request.engine_index;
    if !matches!(index, 0 | 1 | 2 | 3 | 4 | 6) {
        return Err("engine");
    }
    let waifu = index == 0;
    let converter = index == 1;
    let anime = index == 2;
    let caffe = index == 4;
    let cuda = index == 6;

    let models: &[&str] = if request.style_2d {
        &MODELS_2D
    } else {
        &MODELS_3D
    };
    let model_index = if request.style_2d {
        request.model_2d
    } else {
        request.model_3d
    };
    if caffe
        && (request.caffe.as_object().is_none_or(Map::is_empty)
            || !(0..models.len() as i64).contains(&model_index)
            || !(0..3).contains(&request.process_mode))
    {
        return Err("caffe");
    }
    if anime && request.anime.as_object().is_none_or(Map::is_empty) {
        return Err("anime");
    }

    let selector = engine_identity::select(
        Workload::Video,
        usize::try_from(index).map_err(|_| "engine")?,
    )
    .ok_or("engine")?;
    if crate::runtime::definition(selector.engine).is_none() {
        return Err("engine");
    }
    let engine = selector.engine;
    let model = if waifu {
        if request.waifu_variant == 1 {
            "waifu2x-cunet"
        } else if request.waifu_style == 0 {
            "waifu2x-upconv-anime"
        } else {
            "waifu2x-upconv-photo"
        }
    } else if caffe {
        models[usize::try_from(model_index).map_err(|_| "caffe")?]
    } else {
        selector.model
    };

    let anime_configured = request
        .anime
        .get("devices")
        .and_then(Value::as_array)
        .is_some_and(|devices| !devices.is_empty());
    let multi = if waifu {
        request.multi_waifu && request.waifu_version == 0
    } else if converter {
        request.multi_converter
    } else if anime {
        anime_configured
    } else {
        !cuda && !caffe && request.multi_srmd
    };

    let devices = if multi && anime {
        let devices = anime_devices(&request.anime_devices)?;
        if devices.is_empty() {
            return Err("anime_device");
        }
        devices
    } else if multi {
        let rows: &[Device] = if waifu {
            &request.devices_waifu
        } else if converter {
            &request.devices_converter
        } else {
            &request.devices_srmd
        };
        let devices = enabled_devices(rows)?;
        if devices.is_empty() {
            return Err("gpu_none");
        }
        devices
    } else {
        Vec::new()
    };

    let gpu = if cuda || caffe {
        String::new()
    } else if waifu {
        request.gpu_waifu.clone()
    } else if converter {
        request.gpu_converter.clone()
    } else if anime {
        "auto".to_owned()
    } else {
        request.gpu_srmd.clone()
    };
    let processor = if converter {
        let processor = gpu.parse::<u32>().ok();
        if gpu != "auto" && processor.is_none() {
            return Err("processor");
        }
        if gpu == "auto" {
            None
        } else {
            processor
        }
    } else {
        None
    };

    let aspect = match request.aspect_mode {
        0 => "ignore",
        1 => "fit",
        _ => "expand",
    };
    let tta = if cuda {
        false
    } else if caffe {
        request.tta_caffe
    } else if waifu {
        request.tta_waifu
    } else if converter {
        request.tta_converter
    } else {
        request.tta_srmd
    };
    let tile = if cuda || caffe {
        0
    } else if waifu {
        request.tile_waifu
    } else if converter {
        request.tile_converter
    } else {
        request.tile_srmd
    };
    let completion = request.completion.plan();

    let mut body = Map::new();
    body.insert("engine".into(), engine.into());
    body.insert("model".into(), model.into());
    body.insert("scale".into(), json!(request.scale));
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
    body.insert("denoise".into(), json!(request.denoise));
    body.insert("tta".into(), json!(tta));
    body.insert(
        "gpu".into(),
        if gpu.is_empty() || gpu == "auto" {
            Value::Null
        } else {
            json!(gpu)
        },
    );
    body.insert("tile".into(), json!(tile));
    body.insert("devices".into(), json!(devices));
    body.insert("threads".into(), json!(request.threads));
    body.insert("retry_count".into(), json!(completion.retry_count));
    body.insert("bitrate_kbps".into(), json!(completion.bitrate_kbps));
    body.insert("aspect".into(), aspect.into());
    body.insert("conversion".into(), completion.conversion);
    body.insert("output_options".into(), completion.output_options);
    body.insert("audio_output_options".into(), json!([]));
    body.insert("denoise_level".into(), completion.denoise_level);
    body.insert("keep_cache".into(), json!(completion.keep_cache));
    body.insert("segment_duration".into(), completion.segment_duration);
    body.insert("delete_original".into(), json!(completion.delete_original));
    body.insert(
        "replace_original".into(),
        json!(completion.replace_original),
    );
    body.insert("trash_original".into(), json!(completion.trash_original));
    body.insert("trash_replaced".into(), json!(completion.trash_replaced));
    body.insert("output_directory".into(), completion.output_directory);
    body.insert("keep_name".into(), json!(completion.keep_name));
    body.insert("keep_parent".into(), json!(completion.keep_parent));
    body.insert("overwrite".into(), json!(completion.overwrite));
    if let Some(input) = request.interpolation.as_ref() {
        let settings = input.settings()?;
        if let Some(settings) = settings {
            body.insert("interpolation".into(), settings);
            body.insert("queue_row".into(), json!(input.queue_row));
        }
    }
    if caffe {
        body.insert("caffe".into(), request.caffe.clone());
    }
    if converter {
        body.insert(
            "converter".into(),
            json!({
                "processor": processor,
                "block_size": request.tile_converter,
                "disable_gpu": request.converter_disable_gpu,
                "force_opencl": request.converter_force_opencl,
                "tta": request.tta_converter,
            }),
        );
    }
    if anime {
        body.insert("anime".into(), request.anime["anime"].clone());
    }
    Ok(Value::Object(body))
}

#[cfg(test)]
mod tests {
    use super::{plan, Device, UpscalePlan};
    use serde_json::{json, Value};

    fn values(engine_index: i64) -> Value {
        let completion = json!({
            "video_settings": false, "ignore_frame_rate_mode": false,
            "video_copy": false, "audio_copy": false,
            "video_bitrate": 0, "video_bitrate_2mp4": 0, "audio_bitrate_2mp4": 0,
            "extra_2mp4": [], "video_encoder": [], "audio_encoder": [],
            "audio_bitrate_kbps": 0, "pixel_format": [], "extra_output": [],
            "audio_denoise": false, "audio_denoise_level": 0.5,
            "keep_cache": false, "segment": false, "segment_duration": 60,
            "delete_original": false, "replace_original": false,
            "trash_original": false, "trash_replaced": false,
            "output_path": false, "output_directory": "", "keep_name": false,
            "keep_parent": false, "overwrite": false,
            "requested_retry": 1, "forced_retry": 0
        });
        json!({
            "engine_index": engine_index, "scale": 2.0, "denoise": 2, "threads": 4,
            "custom": true, "custom_width": 640, "custom_height": 360, "aspect_mode": 1,
            "style_2d": true, "model_2d": 0, "model_3d": 0, "process_mode": 1,
            "caffe": {"process": "gpu", "gpu": 0, "batch": 1, "crop": 128, "devices": []},
            "anime": {"devices": [], "anime": {"passes": 1}},
            "anime_devices": "",
            "waifu_variant": 0, "waifu_style": 0, "waifu_version": 0,
            "multi_waifu": false, "multi_converter": false, "multi_srmd": false,
            "gpu_waifu": "0", "gpu_converter": "auto", "gpu_srmd": "1",
            "tile_waifu": 256, "tile_converter": 128, "tile_srmd": 200,
            "tta_caffe": false, "tta_waifu": true, "tta_converter": false, "tta_srmd": true,
            "converter_disable_gpu": false, "converter_force_opencl": true,
            "devices_waifu": [], "devices_converter": [], "devices_srmd": [],
            "completion": completion
        })
    }

    fn plan_at(engine_index: i64) -> Result<Value, &'static str> {
        let request: UpscalePlan = serde_json::from_value(values(engine_index)).expect("values");
        plan(&request)
    }

    #[test]
    fn maps_waifu_model_gpu_and_converter_flags() {
        let waifu = plan_at(0).expect("waifu plan");
        assert_eq!(waifu["engine"], "waifu2x-ncnn-vulkan");
        assert_eq!(waifu["model"], "waifu2x-upconv-anime");
        assert_eq!(waifu["gpu"], json!("0"));
        assert_eq!(waifu["tile"], json!(256));
        assert_eq!(waifu["tta"], json!(true));
        assert_eq!(waifu["custom_width"], json!(640));
        assert_eq!(waifu["aspect"], json!("fit"));
        assert!(waifu.get("converter").is_none());

        let converter = plan_at(1).expect("converter plan");
        assert_eq!(converter["gpu"], Value::Null);
        assert_eq!(converter["tile"], json!(128));
        assert_eq!(
            converter["converter"],
            json!({
                "processor": Value::Null, "block_size": 128, "disable_gpu": false,
                "force_opencl": true, "tta": false
            })
        );
    }

    #[test]
    fn refuses_invalid_engines_models_and_converters() {
        assert_eq!(plan_at(5), Err("engine"));
        let mut invalid: UpscalePlan = serde_json::from_value(values(4)).expect("values");
        invalid.model_2d = 7;
        assert_eq!(plan(&invalid), Err("caffe"));
        let mut bad_processor: UpscalePlan = serde_json::from_value(values(1)).expect("values");
        bad_processor.gpu_converter = "gpu-0".into();
        assert_eq!(plan(&bad_processor), Err("processor"));
    }

    #[test]
    fn interpolates_only_when_the_job_enables_it() {
        let mut planned: UpscalePlan = serde_json::from_value(values(0)).expect("values");
        assert!(plan(&planned)
            .expect("waifu plan")
            .get("interpolation")
            .is_none());
        planned.interpolation = Some(
            serde_json::from_value(json!({
                "enabled": true, "queue_row": 3,
                "values": {
                    "engine_index": 0, "model_ifrnet": "", "model_vfi": "rife-v4.6",
                    "multi_gpu": false, "gpu_ids": "", "gpu": "auto",
                    "fps_multiple": 2, "after_scale": false, "tta": false, "uhd": false,
                    "multi_thread": false, "threads": 1, "auto_adjust_threads": false,
                    "tile": 64, "attempts": 1
                }
            }))
            .expect("interpolation input"),
        );
        let planned = plan(&planned).expect("waifu plan");
        assert_eq!(planned["interpolation"]["engine"], "rife-ncnn-vulkan");
        assert_eq!(planned["queue_row"], json!(3));
    }

    #[test]
    fn maps_multi_gpu_rows_and_anime_pairs() {
        let mut multi: UpscalePlan = serde_json::from_value(values(3)).expect("values");
        multi.multi_srmd = true;
        multi.devices_srmd = vec![
            Device {
                id: "0".into(),
                tile: "128".into(),
                enabled: false,
            },
            Device {
                id: "1".into(),
                tile: "64".into(),
                enabled: true,
            },
        ];
        let planned = plan(&multi).expect("srmd plan");
        assert_eq!(planned["devices"], json!([{"id": "1", "tile": 64}]));
        assert_eq!(planned["gpu"], json!("1"));

        multi.devices_srmd.clear();
        assert_eq!(plan(&multi), Err("gpu_none"));
        multi.devices_srmd = vec![Device {
            id: String::new(),
            tile: "64".into(),
            enabled: true,
        }];
        assert_eq!(plan(&multi), Err("gpu"));

        let mut anime: UpscalePlan = serde_json::from_value(values(2)).expect("values");
        anime.anime = json!({"devices": [{"id": "0", "tile": 0}], "anime": {"passes": 2}});
        anime.anime_devices = "0,0:1,2".into();
        let planned = plan(&anime).expect("anime plan");
        assert_eq!(
            planned["devices"],
            json!([{"id": "0", "tile": 0}, {"id": "1", "tile": 2}])
        );
        assert_eq!(planned["anime"], json!({"passes": 2}));
        anime.anime_devices = "0".into();
        assert_eq!(plan(&anime), Err("anime"));
    }
}
