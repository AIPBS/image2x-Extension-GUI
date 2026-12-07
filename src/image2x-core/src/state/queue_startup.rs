//! Prepare a queue and its runtime preflight from a captured UI snapshot.

use serde::de::DeserializeOwned;
use serde_json::{json, Value};
use std::path::Path;

fn decode<T: DeserializeOwned>(value: &Value) -> Result<T, String> {
    serde_json::from_value(value.clone()).map_err(|error| error.to_string())
}

fn reset(queue_id: Option<&str>) -> Result<(), String> {
    crate::state::queue_driver::reset_for(queue_id)?;
    Ok(())
}

/// Start and preflight one captured queue; cancellation discards its startup.
pub(crate) fn run(
    application: &Path,
    inputs: &Value,
    id: &str,
    queue_id: Option<String>,
) -> Result<Value, String> {
    let cancel = crate::ipc::cancel::frames::Cancellation::register(id)?;
    let cancelled = || cancel.is_cancelled();
    if cancelled() {
        return Ok(json!({"cancelled": true}));
    }
    let animation = &inputs["animation"];
    let identity = animation["index"]
        .as_u64()
        .and_then(|index| usize::try_from(index).ok())
        .and_then(|index| {
            crate::runtime::engine_identity::select(
                crate::runtime::engine_identity::Workload::Gif,
                index,
            )
        })
        .map(|identity| json!({"engine": identity.engine, "model": identity.model}))
        .unwrap_or_else(|| json!({}));
    let mut settings = json!({});
    if animation["row_available"].as_bool() == Some(true) {
        let devices =
            decode::<crate::engines::still::device_choices::Choices>(&animation["device_choices"])
                .map(|choices| crate::engines::still::device_choices::plan(&choices))
                .unwrap_or_else(|_| json!({}));
        settings = crate::media::gif::settings::plan(&json!({
            "engine_index": animation["index"],
            "engine": identity["engine"].as_str().unwrap_or(""),
            "model": identity["model"].as_str().unwrap_or(""),
            "widgets": animation["widgets"],
            "caffe": devices["caffe"]["settings"],
            "anime": devices["anime"]["settings"]
        }))
        .unwrap_or_else(|_| json!({}));
    }
    if cancelled() {
        return Ok(json!({"cancelled": true}));
    }
    let mut queue = inputs["queue"].clone();
    queue["action"] = json!("start");
    queue["preparation"]["animation_engine"] = json!(settings["engine"].as_str().unwrap_or(""));
    queue["preparation"]["animation_model"] = json!(settings["model"].as_str().unwrap_or(""));
    let queue = decode::<crate::state::queue_driver::DriverRequest>(&queue)?;
    let queue_data =
        crate::state::queue_driver::execute_scoped(queue, application, queue_id.clone())?;
    let queue_response = json!({"ok": true, "event": "queue_driver", "data": queue_data});
    if cancelled() {
        reset(queue_id.as_deref())?;
        return Ok(json!({"cancelled": true}));
    }
    if !queue_data["issues"].as_array().is_some_and(Vec::is_empty) {
        return Ok(json!({"queue_response": queue_response}));
    }
    let (Some(phases), Some(images), Some(gifs)) = (
        queue_data["phases"].as_array(),
        inputs["image_rows"].as_array(),
        inputs["gif_rows"].as_array(),
    ) else {
        reset(queue_id.as_deref())?;
        return Err("invalid work list".into());
    };
    if phases.len() != 3
        || phases[0].as_array().map(Vec::len) != Some(images.len())
        || phases[1].as_array().map(Vec::len) != Some(gifs.len())
        || !phases[2].is_array()
    {
        reset(queue_id.as_deref())?;
        return Ok(json!({"queue_response": queue_response, "invalid_work_list": true}));
    }
    let video = phases[2]
        .as_array()
        .is_some_and(|rows| rows.iter().any(|row| row["run"].as_bool() == Some(true)));
    let rows = |source: &[Value], phase: usize| -> Vec<Value> {
        source
            .iter()
            .zip(phases[phase].as_array().into_iter().flatten())
            .map(|(row, work)| {
                let mut row = row.clone();
                row["run"] = work["run"].clone();
                row
            })
            .collect()
    };
    let interpolation = decode::<crate::media::video::plan::interpolation::InterpolationPlan>(
        &inputs["interpolation"],
    )
    .map(|plan| crate::media::video::plan::interpolation::plan(&plan))
    .unwrap_or_else(|_| json!({}));
    let mut runtime = inputs["runtime"].clone();
    runtime["gif"] = json!({
        "enabled": video, "rows": rows(gifs, 1),
        "settings_resolved": settings.as_object().is_some_and(|value| !value.is_empty()),
        "engine": settings["engine"].as_str().unwrap_or(""),
        "model": settings["model"].as_str().unwrap_or("")
    });
    runtime["video"]["enabled"] = json!(video);
    runtime["video"]["interpolation_engine"] =
        json!(interpolation["engine"].as_str().unwrap_or(""));
    runtime["video"]["interpolation_model"] = json!(interpolation["model"].as_str().unwrap_or(""));
    if images.is_empty() {
        runtime["image"]["has_still"] = json!(false);
    } else if let Some(object) = runtime.as_object_mut() {
        object.remove("image");
    }
    let preflight = |runtime: &Value| -> Result<Value, String> {
        Ok(crate::runtime::preflight::run(
            application,
            decode(runtime)?,
        ))
    };
    let mut result = match preflight(&runtime) {
        Ok(result) => result,
        Err(error) => {
            reset(queue_id.as_deref())?;
            return Err(error);
        }
    };
    if cancelled() {
        reset(queue_id.as_deref())?;
        return Ok(json!({"cancelled": true}));
    }
    if result["allowed"].as_bool() != Some(true) {
        reset(queue_id.as_deref())?;
        return Ok(json!({"queue_response": queue_response,
            "preflight_response": {"ok": true, "event": "runtime_preflight", "data": result}}));
    }
    let mut scan_failed = false;
    if result["image_required"].as_bool() == Some(true) {
        let request: crate::media::apng::scan::Request = match decode(&json!({
            "enabled": video, "rows": rows(images, 0)
        })) {
            Ok(request) => request,
            Err(error) => {
                reset(queue_id.as_deref())?;
                return Err(error);
            }
        };
        let scan = match crate::media::apng::scan::scan_cancellable(&request, || cancelled()) {
            Ok(scan) => scan,
            Err(_) => {
                reset(queue_id.as_deref())?;
                return Ok(json!({"cancelled": true}));
            }
        };
        scan_failed = scan.rows.iter().any(|row| row.error);
        if cancelled() {
            reset(queue_id.as_deref())?;
            return Ok(json!({"cancelled": true}));
        }
        let mut image = inputs["runtime"]["image"].clone();
        image["has_still"] = json!(scan.any_still);
        runtime["image"] = image;
        result = match preflight(&runtime) {
            Ok(result) => result,
            Err(error) => {
                reset(queue_id.as_deref())?;
                return Err(error);
            }
        };
        if cancelled() {
            reset(queue_id.as_deref())?;
            return Ok(json!({"cancelled": true}));
        }
        if result["allowed"].as_bool() != Some(true) {
            reset(queue_id.as_deref())?;
        }
    }
    if result["allowed"].as_bool() == Some(true) && queue_data["initial_count"].as_u64() == Some(0)
    {
        reset(queue_id.as_deref())?;
    }
    if cancel.try_complete()? {
        reset(queue_id.as_deref())?;
        return Ok(json!({"cancelled": true}));
    }
    Ok(json!({"queue_response": queue_response,
        "preflight_response": {"ok": true, "event": "runtime_preflight", "data": result},
        "scan_failed": scan_failed,
        "anime_device_text": crate::engines::still::anime4k::devices::parse(
            animation["device_choices"]["anime_device_text"].as_str().unwrap_or("")
        ).normalized}))
}
