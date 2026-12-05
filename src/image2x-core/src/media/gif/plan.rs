// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! GIF engine choice, denoise source and resize mode from the raw widget values.

use serde::{Deserialize, Serialize};

#[derive(Debug, Deserialize)]
pub struct Request {
    pub engine: String,
    pub model: String,
    /// Real-CUGAN model variant selection.
    pub variant: i32,
    /// The engine-neutral GIF denoise widget.
    pub denoise: i32,
    /// The Real-CUGAN denoise widget.
    pub realcugan_denoise: i32,
    pub gpu_on_demand: bool,
    /// The custom-resolution aspect choice: exact, keep or expand.
    pub aspect_mode: i32,
}

#[derive(Debug, Serialize)]
pub struct Plan {
    pub engine: String,
    pub model: String,
    pub denoise: i32,
    pub aspect: String,
    pub realcugan: bool,
    /// Which device list supplies this engine's per-pass assignments.
    pub device_source: &'static str,
    /// Whether the job assigns devices per pass.
    pub gpu_on_demand: bool,
    /// Converter jobs need their device rows converted to numeric IDs first.
    pub converter_devices_required: bool,
    /// The engine settings carry every field the engine needs.
    pub include_engine_settings: bool,
}

/// The device list each engine draws its per-pass devices from. The Qt owner
/// only says which of its own widgets holds the list with that name.
fn device_source(engine: &str) -> &'static str {
    match engine {
        "waifu2x-ncnn-vulkan" => "waifu2x",
        "waifu2x-converter" => "converter",
        "anime4k" => "anime4k",
        "srmd-ncnn-vulkan" => "srmd",
        "realsr-ncnn-vulkan" => "realsr",
        "realesrgan-ncnn-vulkan" => "realesrgan",
        "realcugan-ncnn-vulkan" => "realcugan",
        _ => "",
    }
}

pub fn plan(request: &Request) -> Result<Plan, String> {
    let realcugan = request.engine == "realcugan-ncnn-vulkan";
    if request.engine.is_empty()
        || request.model.is_empty()
        || (realcugan && !(0..=2).contains(&request.variant))
    {
        return Err("invalid GIF engine settings".into());
    }
    let converter_devices_required = request.engine == "waifu2x-converter" && request.gpu_on_demand;
    Ok(Plan {
        engine: request.engine.clone(),
        model: request.model.clone(),
        denoise: if realcugan {
            request.realcugan_denoise
        } else {
            request.denoise
        },
        aspect: match request.aspect_mode {
            0 => "exact",
            1 => "fit",
            _ => "expand",
        }
        .to_owned(),
        realcugan,
        device_source: device_source(&request.engine),
        // A converter pass picks its device when the queue reaches it.
        gpu_on_demand: request.gpu_on_demand && !converter_devices_required,
        converter_devices_required,
        include_engine_settings: !realcugan,
    })
}

#[cfg(test)]
mod tests {
    use super::{plan, Request};

    fn request(engine: &str, gpu_on_demand: bool) -> Request {
        Request {
            engine: engine.into(),
            model: "model".into(),
            variant: 1,
            denoise: 2,
            realcugan_denoise: 0,
            gpu_on_demand,
            aspect_mode: 0,
        }
    }

    #[test]
    fn realcugan_takes_its_own_denoise_and_variant() {
        let applied = plan(&request("realcugan-ncnn-vulkan", false)).expect("valid plan");
        assert!(applied.realcugan);
        assert_eq!(applied.denoise, 0);
        assert!(!applied.include_engine_settings);
        assert_eq!(applied.aspect, "exact");
        let mut invalid = request("realcugan-ncnn-vulkan", false);
        invalid.variant = 3;
        assert!(plan(&invalid).is_err());
    }

    #[test]
    fn other_engines_keep_the_gif_denoise_and_settings() {
        let applied = plan(&request("srmd-ncnn-vulkan", false)).expect("valid plan");
        assert!(!applied.realcugan);
        assert_eq!(applied.denoise, 2);
        assert!(applied.include_engine_settings);
        assert_eq!(applied.aspect, "exact");
    }

    #[test]
    fn converter_jobs_convert_their_devices_before_the_run() {
        let converter = plan(&request("waifu2x-converter", true)).expect("valid plan");
        assert!(converter.converter_devices_required);
        assert!(!converter.gpu_on_demand);
        let direct = plan(&request("waifu2x-ncnn-vulkan", true)).expect("valid plan");
        assert!(!direct.converter_devices_required);
        assert!(direct.gpu_on_demand);
    }

    #[test]
    fn aspect_modes_map_to_the_resize_names() {
        for (mode, aspect) in [(0, "exact"), (1, "fit"), (2, "expand")] {
            let mut request = request("srmd-ncnn-vulkan", false);
            request.aspect_mode = mode;
            assert_eq!(plan(&request).expect("valid plan").aspect, aspect);
        }
        let mut empty = request("", false);
        empty.model.clear();
        assert!(plan(&empty).is_err());
    }

    #[test]
    fn each_engine_names_its_own_device_list() {
        for (engine, source) in [
            ("waifu2x-ncnn-vulkan", "waifu2x"),
            ("waifu2x-converter", "converter"),
            ("anime4k", "anime4k"),
            ("srmd-ncnn-vulkan", "srmd"),
            ("realsr-ncnn-vulkan", "realsr"),
            ("realesrgan-ncnn-vulkan", "realesrgan"),
            ("realcugan-ncnn-vulkan", "realcugan"),
        ] {
            assert_eq!(
                plan(&request(engine, true))
                    .expect("valid plan")
                    .device_source,
                source,
                "{engine}"
            );
        }
        // An engine without device rows keeps an empty source.
        assert_eq!(
            plan(&request("waifu2x-caffe", true))
                .expect("valid plan")
                .device_source,
            ""
        );
    }
}
