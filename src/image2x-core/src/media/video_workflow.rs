//! Rust-owned segmented interpolation orchestration with acknowledged callbacks.

use std::collections::HashMap;
use std::sync::{Arc, Condvar, Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

use crate::media::video_orchestration::{next, SegmentRequest};
use crate::media::video_progress::{self, Progress, SegmentAdvance};

#[derive(Debug, Deserialize)]
pub struct WorkflowStart {
    pub job_id: String,
    pub path: String,
    pub duration: i32,
    pub segment_duration: i32,
    pub timeout_ms: u64,
}

struct State {
    action: Option<Value>,
    response: Option<Result<(), String>>,
    outcome: Option<Result<(), String>>,
    cancelled: bool,
    sequence: u64,
}

struct Workflow {
    state: Mutex<State>,
    changed: Condvar,
}

static ACTIVE: OnceLock<Mutex<HashMap<String, Arc<Workflow>>>> = OnceLock::new();

fn registry() -> &'static Mutex<HashMap<String, Arc<Workflow>>> {
    ACTIVE.get_or_init(Default::default)
}

fn lookup(id: &str) -> Result<Arc<Workflow>, String> {
    registry()
        .lock()
        .map_err(|_| "video workflow registry poisoned")?
        .get(id)
        .cloned()
        .ok_or_else(|| "video workflow not found".into())
}

fn callback(workflow: &Workflow, mut action: Value, deadline: Instant) -> Result<(), String> {
    let mut state = workflow
        .state
        .lock()
        .map_err(|_| "video workflow lock poisoned")?;
    if state.cancelled {
        return Err("video workflow cancelled".into());
    }
    state.sequence += 1;
    action["sequence"] = json!(state.sequence);
    state.action = Some(action);
    workflow.changed.notify_all();
    loop {
        if state.cancelled {
            return Err("video workflow cancelled".into());
        }
        if let Some(result) = state.response.take() {
            state.action = None;
            return result;
        }
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err("video workflow exceeded its deadline".into());
        }
        let (next, _) = workflow
            .changed
            .wait_timeout(state, remaining)
            .map_err(|_| "video workflow lock poisoned")?;
        state = next;
    }
}

fn drive(start: &WorkflowStart, workflow: &Workflow, deadline: Instant) -> Result<(), String> {
    let request = SegmentRequest {
        path: start.path.clone(),
        duration: start.duration,
        segment_duration: start.segment_duration,
    };
    loop {
        let plan = next(&request)?;
        let stage = plan["stage"].as_str().ok_or("missing segment stage")?;
        if stage == "finished" {
            callback(workflow, json!({"stage":"finalize"}), deadline)?;
            return Ok(());
        }
        let position = plan["start_time"].as_i64().ok_or("missing segment start")? as i32;
        let length = plan["duration"]
            .as_i64()
            .ok_or("missing segment duration")? as i32;
        let previous = plan["last_clip"].as_i64().ok_or("missing clip number")? as i32;
        if stage == "extract" {
            callback(
                workflow,
                json!({"stage":"extract","start":position,"duration":length}),
                deadline,
            )?;
            video_progress::write(&Progress {
                path: start.path.clone(),
                start_time: position,
                split_complete: true,
                scale_complete: true,
                old_segment_duration: length,
                last_video_clip: previous,
            })?;
        } else if stage == "scale" {
            // Interpolation-only jobs do not scale frames before assembly.
            video_progress::write(&Progress {
                path: start.path.clone(),
                start_time: position,
                split_complete: true,
                scale_complete: true,
                old_segment_duration: length,
                last_video_clip: previous,
            })?;
        }
        let clip = previous
            .checked_add(1)
            .ok_or("video clip number overflow")?;
        callback(
            workflow,
            json!({"stage":"assemble","start":position,"duration":length,"clip":clip}),
            deadline,
        )?;
        video_progress::advance(&SegmentAdvance {
            path: start.path.clone(),
            start_time: position,
            segment_duration: length,
            video_clip: clip,
        })?;
    }
}

/// Start a Rust-owned workflow. An explicit stop request ends its callback wait.
pub fn start(start: WorkflowStart) -> Result<(), String> {
    if start.job_id.is_empty() || start.timeout_ms == 0 {
        return Err("invalid workflow id or timeout".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(start.timeout_ms))
        .ok_or("video workflow timeout is too large")?;
    next(&SegmentRequest {
        path: start.path.clone(),
        duration: start.duration,
        segment_duration: start.segment_duration,
    })?;
    let workflow = Arc::new(Workflow {
        state: Mutex::new(State {
            action: None,
            response: None,
            outcome: None,
            cancelled: false,
            sequence: 0,
        }),
        changed: Condvar::new(),
    });
    {
        // The registry lock covers only ownership lookup, never callbacks or media work.
        let mut active = registry()
            .lock()
            .map_err(|_| "video workflow registry poisoned")?;
        if active.contains_key(&start.job_id) {
            return Err("video workflow id already active".into());
        }
        active.insert(start.job_id.clone(), Arc::clone(&workflow));
    }
    let id = start.job_id.clone();
    let worker_id = id.clone();
    if let Err(error) = thread::Builder::new().spawn(move || {
        let outcome = drive(&start, &workflow, deadline);
        if let Ok(mut state) = workflow.state.lock() {
            let cancelled = state.cancelled;
            state.action = None;
            state.outcome = Some(outcome);
            workflow.changed.notify_all();
            drop(state);
            if cancelled {
                if let Ok(mut active) = registry().lock() {
                    active.remove(&worker_id);
                }
            }
        }
    }) {
        registry()
            .lock()
            .map_err(|_| "video workflow registry poisoned")?
            .remove(&id);
        return Err(format!("video workflow thread: {error}"));
    }
    Ok(())
}

/// Poll one callback or the terminal result; terminal polling releases the job.
pub fn poll(id: &str) -> Result<Value, String> {
    let workflow = lookup(id)?;
    let mut state = workflow
        .state
        .lock()
        .map_err(|_| "video workflow lock poisoned")?;
    if let Some(outcome) = state.outcome.take() {
        drop(state);
        registry()
            .lock()
            .map_err(|_| "video workflow registry poisoned")?
            .remove(id);
        return match outcome {
            Ok(()) => Ok(json!({"stage":"finished"})),
            Err(error) => Err(error),
        };
    }
    if state.response.is_some() {
        return Ok(json!({"stage":"waiting"}));
    }
    Ok(state
        .action
        .clone()
        .unwrap_or_else(|| json!({"stage":"waiting"})))
}

/// Acknowledge exactly the callback currently outstanding.
pub fn respond(id: &str, sequence: u64, error: Option<String>) -> Result<(), String> {
    let workflow = lookup(id)?;
    let mut state = workflow
        .state
        .lock()
        .map_err(|_| "video workflow lock poisoned")?;
    if state.sequence != sequence || state.action.is_none() || state.response.is_some() {
        return Err("video workflow callback is stale".into());
    }
    state.response = Some(match error {
        Some(error) => Err(error),
        None => Ok(()),
    });
    workflow.changed.notify_all();
    Ok(())
}

/// Cancel a workflow waiting for a callback. The caller stops its active media/model child.
pub fn cancel(id: &str) -> Result<(), String> {
    let workflow = lookup(id)?;
    let mut state = workflow
        .state
        .lock()
        .map_err(|_| "video workflow lock poisoned")?;
    state.cancelled = true;
    workflow.changed.notify_all();
    Ok(())
}
