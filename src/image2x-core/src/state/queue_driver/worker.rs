//! Execute a claimed queue row with its dispatch-time job choices.

use std::cell::Cell;
use std::path::PathBuf;
use std::thread;

use serde_json::{json, Value};

use super::{poll, report, run as claim, with_driver, AnimationChoice, Driver, Mode, RowOutcome};
#[path = "snapshot/mod.rs"]
mod snapshot;

thread_local! {
    static QUEUE_WORKER: Cell<bool> = const { Cell::new(false) };
}

fn is_worker() -> bool {
    QUEUE_WORKER.with(Cell::get)
}

pub(crate) fn job_stopped(id: &str) -> Result<bool, String> {
    if !is_worker() {
        return Ok(false);
    }
    with_driver(|driver| {
        if driver.stopped {
            if let Some(worker) = driver
                .workers
                .values_mut()
                .find(|worker| worker.id.as_deref() == Some(id))
            {
                worker.cancelled = true;
                return Ok(true);
            }
        }
        Ok(false)
    })
}

pub(crate) fn job_cancelled(id: &str) -> Result<(), String> {
    if !is_worker() {
        return Ok(());
    }
    with_driver(|driver| {
        if let Some(worker) = driver
            .workers
            .values_mut()
            .find(|worker| worker.id.as_deref() == Some(id))
        {
            worker.cancelled = true;
        }
        Ok(())
    })
}

pub(super) struct Reservation {
    pub(super) worker: &'static str,
    pub(super) id: Option<String>,
    pub(super) cancelled: bool,
}

fn matches_snapshot(worker: &str, phase: usize, row: usize, job: &Value) -> bool {
    let kind = job["kind"].as_str().unwrap_or("");
    let matching_kind = match worker {
        "apng-image" | "apng-animation" => kind == "apng",
        "realcugan-ncnn-vulkan-gif" => kind == "gif",
        "realcugan-ncnn-vulkan-image" => kind == "realcugan-still",
        "video-waifu-srmd-whole" | "video-waifu-srmd-segmented" => kind == "video_upscale",
        "video-real-ncnn" => kind == "video_real",
        "video-interpolation" => kind == "video_interpolation",
        _ => kind == worker,
    };
    matching_kind
        && job["row"].as_u64() == u64::try_from(row).ok()
        && job
            .get("phase")
            .is_none_or(|value| value.as_u64() == u64::try_from(phase).ok())
}

pub(super) fn cancel_active(driver: &mut Driver) -> Result<(), String> {
    crate::ipc::cancel::frames::check_registry()?;
    for worker in driver.workers.values_mut() {
        if let Some(id) = worker.id.as_deref() {
            worker.cancelled |= crate::ipc::cancel::frames::cancel(id);
        }
    }
    Ok(())
}

pub(super) fn stop_and_wait(queue_id: Option<&str>) -> Result<bool, String> {
    loop {
        let state = with_driver(|driver| {
            if queue_id.is_some() && driver.queue_id.as_deref() != queue_id {
                return Ok(None);
            }
            driver.stopped = true;
            cancel_active(driver)?;
            Ok(Some(
                driver.workers.values().any(|worker| worker.id.is_some()),
            ))
        })?;
        match state {
            None => return Ok(false),
            Some(false) => return Ok(true),
            Some(true) => {}
        }
        // A job retains its slot until it has reaped its process tree.
        thread::sleep(std::time::Duration::from_millis(100));
    }
}

pub(super) fn request_stop(queue_id: Option<&str>) -> Result<Value, String> {
    with_driver(|driver| {
        if queue_id.is_some() && driver.queue_id.as_deref() != queue_id {
            return Ok(json!({}));
        }
        driver.stopped = true;
        cancel_active(driver)?;
        Ok(json!({}))
    })
}

pub(super) fn advance(stop: bool, animation: Option<AnimationChoice>) -> Result<Value, String> {
    let animation = animation.map(snapshot::animation_preflight).transpose()?;
    let (unsubmitted, stopped) = with_driver(|driver| {
        driver.stopped |= stop;
        if let Some(animation) = animation {
            if driver.phase < 2
                && (driver.preparation.animation_engine != animation.1
                    || driver.preparation.animation_model != animation.2)
            {
                driver.prepared = None;
            }
            driver.preparation.animation_engine = animation.1;
            driver.preparation.animation_model = animation.2;
            driver.animation_index = Some(animation.0);
        }
        if driver.stopped {
            cancel_active(driver)?;
        }
        let unsubmitted = driver
            .workers
            .iter()
            .filter(|(_, worker)| worker.id.is_none())
            .map(|(key, _)| *key)
            .collect::<Vec<_>>();
        Ok((unsubmitted, driver.stopped))
    })?;
    if stopped {
        for (phase, row) in unsubmitted {
            report(phase, row, RowOutcome::Cancelled, true)?;
        }
    } else if !unsubmitted.is_empty() {
        return Ok(json!({"events": [], "wait": true}));
    }

    let (exclusive, pending, phase) =
        with_driver(|driver| Ok((driver.lease.is_some(), driver.pending, driver.phase)))?;
    if exclusive {
        return with_driver(|driver| {
            Ok(json!({"events": std::mem::take(&mut driver.events), "wait": true}))
        });
    }
    let mut data = if let Some(row) = pending {
        let awaiting = with_driver(|driver| Ok(driver.mode == Mode::Awaiting))?;
        if awaiting {
            let claimed = claim(phase, row, stop)?;
            return choices(phase, row, claimed, Vec::new());
        }
        poll(stop)?
    } else {
        poll(stop)?
    };
    let mut events = std::mem::take(
        data["events"]
            .as_array_mut()
            .ok_or("queue events are missing")?,
    );
    if let Some(index) = events.iter().position(|event| event["kind"] == "dispatch") {
        let event = events.remove(index);
        let phase = event["phase"]
            .as_u64()
            .and_then(|n| usize::try_from(n).ok())
            .ok_or("queue phase is missing")?;
        let row = event["row"]
            .as_u64()
            .and_then(|n| usize::try_from(n).ok())
            .ok_or("queue row is missing")?;
        return choices(phase, row, claim(phase, row, stop)?, events);
    }
    data["events"] = events.into();
    Ok(data)
}

fn choices(
    phase: usize,
    row: usize,
    claimed: Value,
    mut events: Vec<Value>,
) -> Result<Value, String> {
    match claimed["state"].as_str() {
        Some("run") => {
            let animation_index = with_driver(|driver| Ok(driver.animation_index))?;
            events.push(json!({"kind":"choices", "phase":phase, "row":row,
                "worker":claimed["worker"], "engine":claimed["engine"],
                "animation_index":animation_index}));
        }
        Some("wait") => return Ok(json!({"events":events, "wait":true})),
        Some("idle" | "stopped") => {}
        _ => return Err("invalid queue claim response".into()),
    }
    Ok(json!({"events":events, "wait":false}))
}

pub(super) fn submit(phase: usize, row: usize, job: Value, stop: bool) -> Result<Value, String> {
    if stop {
        request_stop(None)?;
    }
    match start(phase, row, &job) {
        Ok(value) => Ok(value),
        Err(message) => {
            let unsubmitted = with_driver(|driver| {
                Ok(driver
                    .workers
                    .get(&(phase, row))
                    .is_some_and(|worker| worker.id.is_none()))
            })?;
            if !unsubmitted {
                return Err(message);
            }
            finish(
                phase,
                row,
                json!({"id":job["id"], "ok":false, "event":"error",
                "data":{"message":message}}),
            )?;
            Ok(json!({"started":false}))
        }
    }
}

pub(super) fn reject(phase: usize, row: usize, message: String) -> Result<Value, String> {
    let unsubmitted = with_driver(|driver| {
        Ok(driver
            .workers
            .get(&(phase, row))
            .is_some_and(|worker| worker.id.is_none()))
    })?;
    if !unsubmitted {
        return Err("queued row is not awaiting choices".into());
    }
    finish(
        phase,
        row,
        json!({"ok":false, "event":"error",
        "data":{"message":message}}),
    )?;
    Ok(json!({}))
}

fn start(phase: usize, row: usize, job: &Value) -> Result<Value, String> {
    let id = job
        .get("id")
        .and_then(Value::as_str)
        .filter(|id| !id.is_empty())
        .ok_or("queued job id is missing")?
        .to_owned();
    let source = job
        .get("source")
        .and_then(Value::as_str)
        .ok_or("queued job source is missing")?;
    if !job.get("choices").is_some_and(Value::is_object) {
        return Err("queued job choices are missing".into());
    }
    let (application, stopped, worker_name, resolution_owner) = with_driver(|driver| {
        let expected = driver
            .paths
            .get(phase)
            .and_then(|rows| rows.get(row))
            .ok_or("queued row is missing")?;
        if source != expected {
            return Err("queued job does not match its row".into());
        }
        if driver
            .workers
            .values()
            .any(|worker| worker.id.as_deref() == Some(&id))
        {
            return Err("queued job id is already active".into());
        }
        let worker = driver
            .workers
            .get_mut(&(phase, row))
            .ok_or("queued row does not own a worker slot")?;
        if worker.id.is_some() || !matches_snapshot(worker.worker, phase, row, job) {
            return Err("queued job does not match its worker".into());
        }
        worker.id = Some(id.clone());
        if driver.stopped {
            worker.cancelled = true;
        }
        if !driver.stopped {
            driver
                .events
                .push(json!({"kind":"job_started", "phase":phase,
                "row":row, "job_id":id, "worker":worker.worker}));
            driver
                .events
                .push(json!({"kind":"status", "phase":phase, "row":row,
                "status":"Processing", "progress":false}));
        }
        Ok((
            driver.application.clone(),
            driver.stopped,
            worker.worker,
            driver
                .temporary
                .as_ref()
                .map(|temporary| temporary.owner.clone()),
        ))
    })?;
    if stopped {
        finish(
            phase,
            row,
            json!({"id":id, "ok":false, "event":"error",
            "data":{"message":"job cancelled"}}),
        )?;
        return Ok(json!({"started":false}));
    }
    let spawn = thread::Builder::new()
        .name("image2x-queue-worker".into())
        .spawn({
            let job = job.clone();
            move || run(phase, row, worker_name, job, application, resolution_owner)
        });
    if let Err(error) = spawn {
        finish(
            phase,
            row,
            json!({"id":id, "ok":false, "event":"error",
            "data":{"message":format!("cannot start queue worker: {error}")}}),
        )?;
        return Ok(json!({"started":false}));
    }
    Ok(json!({"started":true}))
}

fn run(
    phase: usize,
    row: usize,
    worker: &'static str,
    job: Value,
    application: PathBuf,
    owner: Option<String>,
) {
    QUEUE_WORKER.with(|flag| flag.set(true));
    let prepared = snapshot::prepare(worker, row, &job, owner.as_deref()).and_then(|request| {
        serde_json::from_value(request).map_err(|error| snapshot::Error::from(error.to_string()))
    });
    if prepared.is_err() {
        if let Some(id) = job["id"].as_str() {
            if let Err(error) = super::job_stopped(id) {
                eprintln!("queue cancellation state: {error}");
            }
        }
    }
    let response = prepared
        .and_then(|request| {
            crate::handle_request(request, &application, None)
                .map_err(|error| snapshot::Error::from(error.to_string()))
        })
        .and_then(|line| {
            serde_json::from_str::<Value>(&line)
                .map_err(|error| snapshot::Error::from(error.to_string()))
        })
        .unwrap_or_else(|error| {
            json!({"id":job["id"], "ok":false,
            "event":"error", "data":{"message":error.message, "code":error.code}})
        });
    if let Err(error) = finish(phase, row, response) {
        eprintln!("queue worker completion: {error}");
    }
}

fn finish(phase: usize, row: usize, response: Value) -> Result<(), String> {
    let (stopped, cancelled, worker, job_id) = with_driver(|driver| {
        let worker = driver.workers.get(&(phase, row));
        let cancelled = worker.is_some_and(|worker| worker.cancelled);
        let name = worker.map(|worker| worker.worker).unwrap_or_default();
        let job_id = worker.and_then(|worker| worker.id.as_deref());
        Ok((driver.stopped, cancelled, name, job_id.map(str::to_owned)))
    })?;
    let data = response.get("data").unwrap_or(&Value::Null);
    let status = data.get("status").and_then(Value::as_str).unwrap_or("");
    let expected_event = match worker {
        "waifu2x-ncnn-vulkan-image" => "waifu2x_image_result",
        "anime4k-image" | "waifu2x-converter-image" => "anime4k_still_result",
        "srmd-ncnn-vulkan-image" | "srmd-cuda-image" | "waifu2x-caffe-image" => "srmd_image_result",
        "realsr-ncnn-vulkan-image" | "realcugan-ncnn-vulkan-image" => "real_image_result",
        "realesrgan-ncnn-vulkan-image" => "realesrgan_still_result",
        "apng-image" | "apng-animation" => "apng_result",
        "realcugan-ncnn-vulkan-gif" => "gif_result",
        "video-real-ncnn" => "video_real_result",
        "video-interpolation" => "video_interpolation_result",
        "video-waifu-srmd-whole" | "video-waifu-srmd-segmented" => "video_upscale_result",
        _ => "",
    };
    let classification = data.get("classification");
    let classified = classification.is_none()
        || (classification.is_some_and(Value::is_object)
            && classification["success"].as_bool() == Some(true)
            && classification["status"].as_str() == Some(status));
    let success = response["ok"].as_bool() == Some(true)
        && response["event"].as_str() == Some(expected_event)
        && !expected_event.is_empty()
        && response["id"].as_str() == job_id.as_deref()
        && classified
        && matches!(status, "Finished" | "Finished, original file deleted")
        && data["output_path"].as_str().is_some_and(|path| !path.is_empty());
    let row_outcome = if cancelled {
        "cancelled"
    } else if success {
        "finished"
    } else {
        "failed"
    };
    let row_status = match row_outcome {
        "cancelled" => "Interrupted",
        "finished" => status,
        _ => "Failed",
    };
    with_driver(|driver| {
        driver.events.push(json!({"kind":"job_result", "phase":phase,
            "row":row, "response":response, "stopped":stopped, "cancelled":cancelled,
            "worker":worker, "job_id":job_id, "row_outcome":row_outcome,
            "row_status":row_status}));
        Ok(())
    })?;
    // Release only after the job call has returned, even for failure or stop.
    report(
        phase,
        row,
        if cancelled { RowOutcome::Cancelled } else if success { RowOutcome::Finished } else { RowOutcome::Failed },
        stopped,
    )?;
    Ok(())
}
