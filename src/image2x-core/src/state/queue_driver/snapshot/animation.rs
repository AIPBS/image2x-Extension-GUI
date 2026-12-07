//! Resolve GIF and APNG widget snapshots with the existing animation planners.

use serde::de::DeserializeOwned;
use serde_json::{json, Value};

fn parse<T: DeserializeOwned>(value: &Value, name: &str) -> Result<T, String> {
    serde_json::from_value(value.clone()).map_err(|error| format!("{name}: {error}"))
}

pub(super) fn preflight(
    index: i32,
    widgets: Value,
    device_choices: Value,
) -> Result<(i32, String, String), String> {
    let identity = usize::try_from(index).ok().and_then(|index| {
        crate::runtime::engine_identity::select(
            crate::runtime::engine_identity::Workload::Gif,
            index,
        )
    });
    let Some(identity) = identity else {
        return Ok((index, String::new(), String::new()));
    };
    let devices: crate::engines::still::device_choices::Choices =
        parse(&device_choices, "animation device choices")?;
    let devices = crate::engines::still::device_choices::plan(&devices);
    let settings = crate::media::gif::settings::plan(&json!({
        "engine_index": index, "engine": identity.engine, "model": identity.model, "widgets": widgets,
        "anime": devices["anime"]["settings"], "caffe": devices["caffe"]["settings"]
    }));
    let model = settings
        .ok()
        .and_then(|value| value["model"].as_str().map(str::to_owned))
        .unwrap_or_default();
    Ok((index, identity.engine.into(), model))
}

pub(super) fn prepare(
    worker: &str,
    snapshot: &Value,
    custom: Option<[i32; 2]>,
) -> Result<Value, String> {
    let choices = &snapshot["choices"];
    let apng = worker != "realcugan-ncnn-vulkan-gif";
    let unavailable = if apng {
        "The selected APNG engine is unavailable on Linux."
    } else {
        "Invalid GIF engine settings."
    };
    let mut job = json!({
        "requested_scale": choices["scale"], "requested_retry": choices["requested_retry"],
        "forced_retry": choices["forced_retry"], "timeout_ms": choices["timeout_ms"],
        "disable_resize": if apng { json!(false) } else { choices["disable_resize"].clone() },
        "optimize": if apng { json!(false) } else { choices["optimize"].clone() },
        "always_use_2x": choices["always_use_2x"]
    });
    if apng {
        job["finish"] = snapshot["finish"].clone();
        job["scale_label"] = choices["scale_label"].clone();
        job["naming_denoise"] = choices["denoise"].clone();
    } else if let Some(finish) = snapshot["finish"].as_object() {
        for (name, value) in finish {
            job[name.as_str()] = value.clone();
        }
    }
    let mut raw = json!({"engine_index": choices["engine_index"], "widgets": choices["widgets"]});
    let index = raw["engine_index"]
        .as_u64()
        .and_then(|n| usize::try_from(n).ok())
        .ok_or("invalid animation engine")?;
    let identity = crate::runtime::engine_identity::select(
        crate::runtime::engine_identity::Workload::Gif,
        index,
    )
    .ok_or(unavailable)?;
    let device_choices: crate::engines::still::device_choices::Choices =
        parse(&choices["device_controls"], "animation device choices")?;
    let device = crate::engines::still::device_choices::plan(&device_choices);
    raw["engine"] = json!(identity.engine);
    raw["model"] = json!(identity.model);
    raw["caffe"] = device["caffe"]["settings"].clone();
    raw["anime"] = device["anime"]["settings"].clone();
    let mut settings =
        crate::media::gif::settings::plan(&raw).map_err(|_| unavailable.to_owned())?;
    if apng {
        job["always_use_2x"] = settings["always_use_2x"].clone();
    }
    let mut plan_input = json!({
        "variant": choices["realcugan_variant"], "denoise": choices["denoise"],
        "realcugan_denoise": choices["realcugan_denoise"], "aspect_mode": choices["aspect_mode"]
    });
    plan_input["engine"] = json!(identity.engine);
    plan_input["model"] = settings["model"].clone();
    plan_input["gpu_on_demand"] = settings["gpu_on_demand"].clone();
    let request: crate::media::gif::plan::Request = parse(&plan_input, "animation plan")?;
    let plan = crate::media::gif::plan::plan(&request).map_err(|_| unavailable.to_owned())?;
    if plan.converter_devices_required {
        let rows = snapshot["devices"]["converter"].clone();
        let devices = parse(&rows, "Converter devices")?;
        let result = crate::engines::still::devices::control_request(
            crate::engines::still::devices::Request::Converter { devices },
        )?;
        if result.notice != "none" {
            return Err(format!(
                "invalid Converter processor settings: {}",
                result.notice
            ));
        }
        let mut selected = Vec::new();
        for device in result.devices {
            selected.push(json!({"id": device.id, "tile": device.tile.parse::<u32>()
                .map_err(|_| "invalid Converter block size")?}));
        }
        settings["devices"] = json!(selected);
        settings["gpu_on_demand"] = json!(false);
    }
    let list = if !plan.gpu_on_demand {
        json!([])
    } else if plan.device_source == "anime4k" {
        device["anime_still"].clone()
    } else {
        snapshot["devices"]
            .get(plan.device_source)
            .cloned()
            .ok_or("missing animation device snapshot")?
    };
    job["type"] = json!(if worker == "realcugan-ncnn-vulkan-gif" {
        "process_gif"
    } else {
        "process_apng"
    });
    job["engine"] = json!(plan.engine);
    job["model"] = json!(plan.model);
    job["denoise"] = if apng {
        choices["denoise"].clone()
    } else {
        json!(plan.denoise)
    };
    job["aspect"] = json!(plan.aspect);
    job["gpu_on_demand"] = json!(plan.gpu_on_demand);
    job["gpu_devices"] = list;
    job["custom_width"] = json!(custom.map(|size| size[0]));
    job["custom_height"] = json!(custom.map(|size| size[1]));
    if plan.include_engine_settings {
        job["engine_settings"] = settings;
    } else {
        let multi = if apng {
            plan.gpu_on_demand
        } else {
            choices["output_path_enabled"].as_bool().unwrap_or(false)
        };
        let raw_options = json!({
            "multi_gpu": multi, "tta": multi, "gpu": choices["realcugan_gpu"],
            "tile": choices["realcugan_tile"], "threads": choices["threads"],
            "variant": choices["realcugan_variant"], "devices": snapshot["devices"]["realcugan"]
        });
        if apng {
            job["realcugan_options"] = raw_options;
        } else {
            let options: crate::engines::still::real::realcugan::MediaOptions =
                parse(&raw_options, "Real-CUGAN options")?;
            let planned = crate::engines::still::real::realcugan::media_options(&options)
                .map_err(|_| "Invalid GIF engine settings.".to_owned())?;
            job["options"] = json!(planned.options);
        }
    }
    if worker != "realcugan-ncnn-vulkan-gif" {
        job["animation_plan"] = plan_input;
    }
    Ok(job)
}
