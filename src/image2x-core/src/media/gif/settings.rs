//! Animation engine settings from the selected widget values.

use serde_json::{json, Value};

fn widget<'a>(values: &'a Value, name: &str) -> &'a Value {
    &values[name]
}

fn index(values: &Value, name: &str) -> i64 {
    widget(values, name)["index"].as_i64().unwrap_or(0)
}

fn text<'a>(values: &'a Value, name: &str) -> &'a str {
    widget(values, name)["text"].as_str().unwrap_or("")
}

fn checked(values: &Value, name: &str) -> bool {
    widget(values, name).as_bool().unwrap_or(false)
}

fn selected_key(model: &Value, entries: &Value, values: &Value) -> Result<String, String> {
    let selector = model["select_widget"].as_str().unwrap_or("");
    if selector.is_empty() {
        return Ok("0".into());
    }
    let key = index(values, selector).to_string();
    if entries.get(&key).is_some() {
        return Ok(key);
    }
    let entries = entries.as_object().ok_or("invalid model entries")?;
    let key = if model["select_fallback"] == "last" {
        entries.keys().next_back()
    } else {
        entries.keys().next()
    };
    key.cloned().ok_or_else(|| "empty model entries".into())
}

fn model_value(model: &Value, values: &Value, identity: &str) -> Result<String, String> {
    match model["kind"].as_str() {
        Some("identity") => Ok(identity.into()),
        Some("text") => {
            let entries = &model["text_widgets"];
            let key = selected_key(model, entries, values)?;
            Ok(text(values, entries[&key].as_str().unwrap_or("")).into())
        }
        Some("table") => {
            let entries = &model["tables"];
            let key = selected_key(model, entries, values)?;
            let name = model["index_widget"].as_str()
                .or_else(|| model["index_widgets"][&key].as_str())
                .unwrap_or("");
            let items = entries[&key].as_array().ok_or("invalid model table")?;
            let chosen = usize::try_from(index(values, name)).ok().and_then(|i| items.get(i))
                .or_else(|| if model["index_fallback"] == "last" { items.last() } else { None });
            Ok(chosen.and_then(Value::as_str).ok_or("invalid model selection")?.into())
        }
        _ => Err("invalid model policy".into()),
    }
}

fn field<'a>(row: &'a Value, values: &'a Value, key: &str) -> &'a Value {
    let field = &row[key];
    match field["widget"].as_str() {
        Some(name) => widget(values, name),
        None => &field["value"],
    }
}

fn multi(row: &Value, values: &Value) -> bool {
    let entry = &row["multi"];
    if !field(row, values, "multi").as_bool().unwrap_or(false) {
        return false;
    }
    let requires = &entry["requires"];
    let Some(name) = requires["widget"].as_str() else { return true };
    match requires.get("value") {
        Some(expected) => index(values, name) == expected.as_i64().unwrap_or(0),
        None => checked(values, name),
    }
}

fn filters(values: &Value, suffix: &str) -> i64 {
    ["MedianBlur", "MeanBlur", "CASSharping", "GaussianBlurWeak", "GaussianBlur",
     "BilateralFilter", "BilateralFilterFaster"]
        .iter().enumerate()
        .filter(|(_, name)| checked(values, &format!("checkBox_{name}_{suffix}_Anime4k")))
        .fold(0, |bits, (i, _)| bits | (1 << i))
}

/// Resolve the animation policy against the values collected by Qt.
pub fn plan(request: &Value) -> Result<Value, String> {
    let values = &request["widgets"];
    let key = request["engine_index"].as_i64().unwrap_or(-1).to_string();
    let table = crate::engines::widget_policy::table();
    let row = table["gif_engines"].get(&key).ok_or("invalid animation engine")?;
    let model = model_value(&row["model"], values, request["model"].as_str().unwrap_or(""))?;
    let gpu = field(row, values, "gpu");
    let gpu = gpu["text"].as_str().or_else(|| gpu.as_str()).unwrap_or("");
    let tile = field(row, values, "tile").as_i64().unwrap_or(0);
    let tta = field(row, values, "tta").as_bool().unwrap_or(false);
    let multi = multi(row, values);
    let count = widget(values, "spinBox_ThreadNum_gif_internal").as_i64().unwrap_or(0);
    let always = checked(values, row["always_use_2x"].as_str().unwrap_or(""));
    let mut settings = json!({
        "engine": request["engine"], "model": model,
        "gpu": if gpu.is_empty() || gpu == "auto" { Value::Null } else { json!(gpu) },
        "tile": tile, "tta": tta, "gpu_on_demand": multi,
        "threads": format!("{count}:{count}:{count}"), "caffe": null,
        "always_use_2x": always,
    });
    match row["block"].as_str().unwrap_or("") {
        "converter" => {
            let processor = if gpu == "auto" { Value::Null } else {
                json!(gpu.trim().parse::<u32>().map_err(|_| "invalid converter processor")?)
            };
            settings["converter"] = json!({
                "processor": processor, "block_size": tile, "tta": tta,
                "disable_gpu": checked(values, "checkBox_DisableGPU_converter"),
                "force_opencl": checked(values, "checkBox_ForceOpenCL_converter")
            });
        }
        "caffe" => {
            if !request["caffe"].is_object() || request["caffe"].as_object().is_some_and(|x| x.is_empty()) {
                return Err("invalid Caffe settings".into());
            }
            settings["caffe"] = request["caffe"].clone();
        }
        "anime4k" => {
            let anime = &request["anime"];
            if !anime.is_object() || anime.as_object().is_some_and(|x| x.is_empty()) {
                return Err("invalid Anime4K settings".into());
            }
            settings["anime"] = json!({
                "fast_mode": checked(values, "checkBox_FastMode_Anime4K"),
                "gpu_mode": checked(values, "checkBox_GPUMode_Anime4K"),
                "gpgpu_model": text(values, "comboBox_GPGPUModel_A4k"),
                "opencl_parallel_io": checked(values, "checkBox_OpenCLParallelIO_A4k"),
                "opencl_command_queues": widget(values, "spinBox_OpenCLCommandQueues_A4k"),
                "acnet": checked(values, "checkBox_ACNet_Anime4K"),
                "hdn_mode": checked(values, "checkBox_HDNMode_Anime4k"),
                "preserve_alpha": true,
                "passes": widget(values, "spinBox_Passes_Anime4K"),
                "push_color_count": widget(values, "spinBox_PushColorCount_Anime4K"),
                "push_color_strength": widget(values, "doubleSpinBox_PushColorStrength_Anime4K"),
                "push_gradient_strength": widget(values, "doubleSpinBox_PushGradientStrength_Anime4K"),
                "pre_processing_filters": if checked(values, "checkBox_EnablePreProcessing_Anime4k") {
                    json!(filters(values, "Pre"))
                } else { Value::Null },
                "post_processing_filters": if checked(values, "checkBox_EnablePostProcessing_Anime4k") {
                    json!(filters(values, "Post"))
                } else { Value::Null },
                "gpu": null
            });
            if multi {
                settings["devices"] = anime["devices"].clone();
                settings["gpu_on_demand"] = json!(false);
            }
        }
        _ => {}
    }
    Ok(settings)
}
