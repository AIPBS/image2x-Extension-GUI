// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Frame-interpolation settings: engine, model, devices and attempts.

use serde::Deserialize;
use serde_json::{json, Value};

use crate::runtime::engine_identity::{self, Workload};

/// The VFI widgets in their raw UI form.
#[derive(Debug, Deserialize)]
pub struct InterpolationPlan {
    pub engine_index: i64,
    pub model_ifrnet: String,
    pub model_vfi: String,
    pub multi_gpu: bool,
    pub gpu_ids: String,
    pub gpu: String,
    pub fps_multiple: u32,
    pub after_scale: bool,
    pub tta: bool,
    pub uhd: bool,
    pub multi_thread: bool,
    pub threads: u32,
    pub auto_adjust_threads: bool,
    pub tile: u32,
    pub attempts: u32,
}

/// A negative or unknown selector keeps the empty identities the UI sent.
pub(crate) fn plan(request: &InterpolationPlan) -> Value {
    let selector = usize::try_from(request.engine_index)
        .ok()
        .and_then(|index| engine_identity::select(Workload::FrameInterpolation, index))
        .filter(|selector| crate::runtime::definition(selector.engine).is_some());
    let engine = selector.map_or("", |selector| selector.engine);
    // RIFE and IFRNet take the model chosen by the user; CAIN and DAIN fix it.
    let model = if request.engine_index == 3 {
        request.model_ifrnet.trim()
    } else if request.engine_index == 0 {
        request.model_vfi.trim()
    } else {
        selector.map_or("", |selector| selector.model)
    };
    let mut ids: Vec<String> = Vec::new();
    if request.multi_gpu {
        let text = request.gpu_ids.trim().replace('，', ",");
        let text = text.replace([' ', '　'], "");
        for id in text.split(',').filter(|id| !id.is_empty()) {
            if !ids.iter().any(|existing| existing == id) {
                ids.push(id.to_owned());
            }
        }
    }
    let gpu = request.gpu.trim();
    json!({
        "engine": engine,
        "model": model,
        "fps_multiple": request.fps_multiple,
        "after_scale": request.after_scale,
        "tta": request.tta,
        "uhd": request.uhd,
        "gpu": if request.multi_gpu || gpu.eq_ignore_ascii_case("auto") {
            Value::Null
        } else {
            json!(gpu)
        },
        "gpu_ids": ids,
        "multi_gpu": request.multi_gpu,
        "multi_thread": request.multi_thread,
        "threads": request.threads,
        "auto_adjust_threads": request.auto_adjust_threads,
        "tile": request.tile,
        "attempts": request.attempts,
    })
}

#[cfg(test)]
mod tests {
    use super::{plan, InterpolationPlan};
    use serde_json::{json, Value};

    fn values(engine_index: i64) -> Value {
        json!({
            "engine_index": engine_index,
            "model_ifrnet": " IFRNet_Vimeo90K ", "model_vfi": " rife-v4.6 ",
            "multi_gpu": true, "gpu_ids": "0，1, 0,2", "gpu": " auto ",
            "fps_multiple": 4, "after_scale": true, "tta": true, "uhd": false,
            "multi_thread": true, "threads": 3, "auto_adjust_threads": true,
            "tile": 128, "attempts": 6
        })
    }

    fn plan_at(engine_index: i64) -> Value {
        let request: InterpolationPlan =
            serde_json::from_value(values(engine_index)).expect("values");
        plan(&request)
    }

    #[test]
    fn maps_user_models_and_normalizes_device_ids() {
        let ifrnet = plan_at(3);
        assert_eq!(ifrnet["engine"], "ifrnet-ncnn-vulkan");
        assert_eq!(ifrnet["model"], "IFRNet_Vimeo90K");
        assert_eq!(ifrnet["gpu"], Value::Null);
        assert_eq!(ifrnet["gpu_ids"], json!(["0", "1", "2"]));
        assert_eq!(ifrnet["attempts"], json!(6));
        assert_eq!(ifrnet["multi_gpu"], json!(true));

        let cain = plan_at(1);
        assert_eq!(cain["engine"], "cain-ncnn-vulkan");
        assert_eq!(cain["model"], "cain");
    }

    #[test]
    fn keeps_empty_identities_for_unknown_selectors() {
        let unknown = plan_at(9);
        assert_eq!(unknown["engine"], json!(""));
        assert_eq!(unknown["model"], json!(""));
    }
}
