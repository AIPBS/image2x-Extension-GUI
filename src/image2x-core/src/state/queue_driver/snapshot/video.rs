//! Turn dispatch-time video widget snapshots into existing video job requests.

use serde::de::DeserializeOwned;
use serde_json::{json, Map, Value};

use crate::engines::still::device_choices;
use crate::media::{gif, video};
use crate::runtime::engine_identity::{self, Workload};

fn object(value: &Value, name: &str) -> Result<Map<String, Value>, String> {
    value
        .get(name)
        .and_then(Value::as_object)
        .cloned()
        .ok_or_else(|| format!("missing video {name}"))
}

fn decode<T: DeserializeOwned>(value: Value) -> Result<T, String> {
    serde_json::from_value(value).map_err(|error| format!("invalid video choices: {error}"))
}

fn upscale_choices(
    choices: &mut Map<String, Value>,
    devices: &Map<String, Value>,
) -> Result<(), String> {
    let raw = devices
        .get("device_choices")
        .ok_or("missing video device choices")?;
    let parsed: device_choices::Choices = decode(raw.clone())?;
    let selected = device_choices::plan(&parsed);
    let caffe = selected["caffe"]["settings"].clone();
    let anime = selected["anime"]["settings"].clone();
    let identity = engine_identity::select(Workload::Gif, 3).ok_or("anime")?;
    let widgets = choices
        .remove("anime_widgets")
        .ok_or("missing Anime4K widgets")?;
    let animation = if widgets.as_object().is_some_and(|values| !values.is_empty()) {
        gif::settings::plan(&json!({
            "engine_index": 3,
            "engine": identity.engine,
            "model": identity.model,
            "widgets": widgets,
            "caffe": caffe.clone(),
            "anime": anime,
        }))
        .unwrap_or_else(|_| json!({}))
    } else {
        json!({})
    };
    choices.insert("caffe".into(), caffe);
    choices.insert("anime".into(), animation);
    choices.insert("anime_devices".into(), raw["anime_device_text"].clone());
    for name in ["devices_waifu", "devices_converter", "devices_srmd"] {
        choices.insert(
            name.into(),
            devices.get(name).cloned().ok_or("missing video devices")?,
        );
    }
    Ok(())
}

/// Plan an existing job from one UI-thread snapshot and its queue-owned resolution.
///
/// The returned JSON is the existing request wire shape; `Request` is deserialize-only,
/// so the queue can pass it to the same handler as other submitted jobs.
pub(crate) fn plan_video(
    snapshot: &Value,
    resolution: Option<(u32, u32)>,
    id: &str,
    row: usize,
) -> Result<Value, String> {
    let kind = snapshot["kind"].as_str().ok_or("missing video kind")?;
    let source = snapshot["source"].as_str().ok_or("missing video source")?;
    if snapshot["row"].as_u64() != u64::try_from(row).ok() {
        return Err("video row does not match its snapshot".into());
    }
    let timeout = snapshot["timeout_ms"]
        .as_u64()
        .ok_or("missing video timeout")?;
    let completion = snapshot
        .get("completion")
        .cloned()
        .ok_or("missing video completion")?;
    let mut interpolation = object(snapshot, "interpolation")?;
    interpolation.insert("queue_row".into(), json!(row));

    let mut job = match kind {
        "video_upscale" | "video_real" => {
            let mut choices = object(snapshot, "choices")?;
            let devices = object(snapshot, "devices")?;
            if kind == "video_upscale" {
                upscale_choices(&mut choices, &devices)?;
            } else {
                for name in ["devices_realsr", "devices_realesrgan"] {
                    choices.insert(
                        name.into(),
                        devices.get(name).cloned().ok_or("missing video devices")?,
                    );
                }
            }
            let (width, height) = resolution.unwrap_or((0, 0));
            choices.insert("custom".into(), json!(resolution.is_some()));
            choices.insert("custom_width".into(), json!(width));
            choices.insert("custom_height".into(), json!(height));
            choices.insert("completion".into(), completion);
            choices.insert("interpolation".into(), Value::Object(interpolation));
            if kind == "video_upscale" {
                let input: video::plan::upscale::UpscalePlan = decode(Value::Object(choices))?;
                video::plan::upscale::plan(&input).map_err(str::to_owned)?
            } else {
                let input: video::plan::real::RealPlan = decode(Value::Object(choices))?;
                video::plan::real::plan(&input).map_err(str::to_owned)?
            }
        }
        "video_interpolation" => {
            let completion: video::plan::completion::Completion = decode(completion)?;
            let values = interpolation
                .remove("values")
                .ok_or("missing interpolation choices")?;
            let input: video::plan::interpolation::InterpolationPlan = decode(values)?;
            let mut request = video::plan::completion::request(&completion);
            request["interpolation"] = video::plan::interpolation::plan(&input);
            request["queue_row"] = json!(row);
            request
        }
        _ => return Err("invalid video kind".into()),
    };
    let fields = job.as_object_mut().ok_or("invalid planned video job")?;
    fields.insert(
        "type".into(),
        json!(match kind {
            "video_upscale" => "video_upscale",
            "video_real" => "process_video_real",
            _ => "process_video_interpolation",
        }),
    );
    fields.insert("id".into(), json!(id));
    fields.insert(
        if kind == "video_real" {
            "input_path"
        } else {
            "source"
        }
        .into(),
        json!(source),
    );
    fields.insert("timeout_ms".into(), json!(timeout));
    Ok(job)
}
