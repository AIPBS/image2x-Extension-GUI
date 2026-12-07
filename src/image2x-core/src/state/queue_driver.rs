// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Queue orchestration: eligibility, order, worker slots, stop points and events.
//!
//! The driver owns work-list order, preparation, worker leases and job execution.
//! Qt supplies choices for each claimed row and renders the resulting events.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};

use serde::Deserialize;
use serde_json::{json, Value};

use super::queue;
use super::queue::output::OutputRequest;
use super::queue::prepare::{self, Decision, Notice, Preparation, Temporary};
use super::queue::progress::{self, PreflightOutcome, ProgressRequest};
use super::queue::slots::{self, PlannedRow, SlotRequest};

#[path = "queue_driver/retry.rs"]
mod retry;
#[path = "queue_driver/worker.rs"]
mod worker;
pub(crate) use worker::{job_cancelled, job_stopped};

/// One driver request.
#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum DriverRequest {
    Start {
        limit: usize,
        statuses: Vec<String>,
        reprocess_finished: bool,
        phase_counts: Vec<usize>,
        paths: Vec<Vec<String>>,
        /// The output directory the owner typed, when its toggle is on.
        #[serde(default)]
        output: OutputRequest,
        #[serde(default)]
        preparation: Preparation,
    },
    Poll {
        #[serde(default)]
        stop: bool,
    },
    /// Advance scheduling and request choices when a worker slot is available.
    Advance {
        #[serde(default)]
        stop: bool,
        #[serde(default)]
        animation: Option<AnimationChoice>,
    },
    Run {
        phase: usize,
        row: usize,
        #[serde(default)]
        stop: bool,
    },
    /// Submit the complete choices for the row that just acquired a slot.
    Submit {
        phase: usize,
        row: usize,
        job: Value,
        #[serde(default)]
        stop: bool,
    },
    Reject {
        phase: usize,
        row: usize,
        message: String,
    },
    Result {
        phase: usize,
        row: usize,
        outcome: RowOutcome,
        #[serde(default)]
        stop: bool,
    },
    /// Resolve a finished queue against a stop that raced the last poll.
    Settle {
        #[serde(default)]
        stop: bool,
    },
    /// Stop resolution comes from the queue slot table; the UI holds no count.
    Watch {
        #[serde(default)]
        confirmed: bool,
    },
    ForceRetry {
        #[serde(default)]
        animation_job: Option<String>,
        #[serde(default)]
        stop: bool,
        #[serde(default)]
        target_queue_id: Option<String>,
    },
    Stop {
        target_queue_id: String,
    },
    Discard {
        target_queue_id: String,
    },
    Reset,
}

/// Completion or preflight result for a dispatched row.
#[derive(Clone, Copy, Debug, PartialEq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum RowOutcome {
    Finished,
    Skipped,
    Failed,
    Cancelled,
    CleanupFailed,
}

/// The animation selector as it was observed for this dispatch.
#[derive(Debug, Deserialize)]
pub struct AnimationChoice {
    index: i32,
    widgets: Value,
    device_choices: Value,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
enum Mode {
    #[default]
    Idle,
    Advance,
    Awaiting,
    Stopping,
    Aborting,
    Finishing,
    Finished,
}

/// A row decision that survives the wait for a free worker slot.
struct PreparedRow {
    phase: usize,
    row: usize,
    decision: Decision,
}

#[derive(Default)]
struct Driver {
    mode: Mode,
    phase: usize,
    paths: Vec<Vec<String>>,
    // The dispatched row the Qt owner has not reported yet.
    pending: Option<usize>,
    lease: Option<(usize, usize)>,
    workers: HashMap<(usize, usize), worker::Reservation>,
    stopped: bool,
    queue_id: Option<String>,
    latest_epoch: u64,
    retry_attempts: u32,
    animation_index: Option<i32>,
    // Whether the finished queue completed without a stop.
    completed: bool,
    events: Vec<Value>,
    preparation: Preparation,
    application: PathBuf,
    prepared: Option<PreparedRow>,
    temporary: Option<Temporary>,
}

static DRIVER: OnceLock<Mutex<Driver>> = OnceLock::new();

fn slots(request: SlotRequest) -> Result<Value, String> {
    slots::execute(request)
}

fn drained() -> Result<bool, String> {
    Ok(slots(SlotRequest::Drain)?
        .get("drained")
        .and_then(Value::as_bool)
        .unwrap_or(false))
}

/// Queue the table status and progress decision held in one preflight result.
fn push_status(events: &mut Vec<Value>, data: &Value, phase: usize, row: usize) {
    let status = data
        .get("status")
        .and_then(Value::as_str)
        .unwrap_or_default();
    let diagnostic = data
        .get("diagnostic")
        .and_then(Value::as_str)
        .unwrap_or_default();
    if status.is_empty() && diagnostic.is_empty() {
        return;
    }
    events.push(json!({
        "kind": "status",
        "phase": phase,
        "row": row,
        "status": status,
        "progress": data.get("progress").and_then(Value::as_bool).unwrap_or(false),
        "diagnostic": diagnostic,
    }));
}

/// Push the table status and progress decision for one preflight outcome.
fn push_preflight(
    events: &mut Vec<Value>,
    outcome: PreflightOutcome,
    phase: usize,
    row: usize,
) -> Result<(), String> {
    let data = progress::execute(ProgressRequest::Preflight {
        outcome,
        source: None,
    })?;
    push_status(events, &data, phase, row);
    Ok(())
}

fn push_notice(events: &mut Vec<Value>, notice: Notice) -> Result<(), String> {
    let mut event = serde_json::to_value(&notice).map_err(|error| error.to_string())?;
    event["kind"] = json!("notice");
    events.push(event);
    Ok(())
}

fn push_notices(events: &mut Vec<Value>, notices: Vec<Notice>) -> Result<(), String> {
    for notice in notices {
        push_notice(events, notice)?;
    }
    Ok(())
}

/// Drop a temporary record whose row never reached cleanup.
fn release_temporary(driver: &mut Driver) -> Result<(), String> {
    if let Some(temporary) = driver.temporary.take() {
        if let Err(detail) = prepare::remove_temporary(&temporary) {
            push_notice(
                &mut driver.events,
                Notice::TemporaryResolutionRemoveFailed { detail },
            )?;
        }
    }
    Ok(())
}

fn with_driver<T>(operation: impl FnOnce(&mut Driver) -> Result<T, String>) -> Result<T, String> {
    let mutex = DRIVER.get_or_init(|| Mutex::new(Driver::default()));
    let mut driver = mutex.lock().map_err(|_| "queue driver lock is poisoned")?;
    operation(&mut driver)
}

fn planned_rows(phases: &[Vec<Value>]) -> Result<Vec<Vec<PlannedRow>>, String> {
    phases
        .iter()
        .map(|rows| {
            rows.iter()
                .map(|row| {
                    let index = row
                        .get("row")
                        .and_then(Value::as_u64)
                        .ok_or("queue row index is missing")?;
                    let run = row
                        .get("run")
                        .and_then(Value::as_bool)
                        .ok_or("queue row eligibility is missing")?;
                    Ok(PlannedRow {
                        row: usize::try_from(index).map_err(|_| "queue row index is too large")?,
                        run,
                    })
                })
                .collect::<Result<Vec<_>, String>>()
        })
        .collect()
}

/// The facts a start needs; the owner sends them, this module decides.
struct Start<'a> {
    limit: usize,
    statuses: &'a [String],
    reprocess_finished: bool,
    phase_counts: &'a [usize],
    paths: &'a [Vec<String>],
    output: &'a OutputRequest,
    preparation: Preparation,
    application: &'a Path,
    queue_id: Option<String>,
}

fn start(request: Start<'_>) -> Result<Value, String> {
    let Start {
        limit,
        statuses,
        reprocess_finished,
        phase_counts,
        paths,
        output,
        preparation,
        application,
        queue_id,
    } = request;
    // A refused start names every reason in display order and changes nothing.
    let issues = output.issues(phase_counts);
    if !issues.is_empty() {
        return Ok(json!({
            "issues": issues,
            "output_directory": output.directory(),
        }));
    }
    if limit == 0 {
        return Err("queue worker limit must be positive".into());
    }
    if phase_counts.len() != 3 || paths.len() != 3 {
        return Err("invalid queue work list".into());
    }
    if (0..3).any(|phase| paths[phase].len() != phase_counts[phase]) {
        return Err("queue work list does not match its phases".into());
    }
    let (initial_count, scheduled) = queue::plan(statuses, reprocess_finished);
    let phases = queue::phases(&scheduled, phase_counts)?;
    let rows = planned_rows(&phases)?;
    with_driver(|driver| {
        let epoch = queue_id.as_deref().and_then(|id| id.parse::<u64>().ok());
        if epoch.is_some_and(|epoch| epoch < driver.latest_epoch) {
            return Err("queue run has ended".into());
        }
        slots(SlotRequest::Start { limit })?;
        if let Err(message) = slots(SlotRequest::Configure { phases: rows }) {
            let _ = slots(SlotRequest::Reset);
            return Err(message);
        }
        release_temporary(driver)?;
        let latest_epoch = epoch
            .unwrap_or(driver.latest_epoch)
            .max(driver.latest_epoch);
        *driver = Driver {
            mode: Mode::Advance,
            paths: paths.to_vec(),
            preparation,
            application: application.to_path_buf(),
            queue_id,
            latest_epoch,
            retry_attempts: 1,
            ..Driver::default()
        };
        Ok(())
    })?;
    Ok(json!({
        "initial_count": initial_count,
        "scheduled": scheduled,
        "phases": phases,
        "progress_max": statuses.len(),
        // Force retry is available until the queue leaves the image phase.
        "force_retry": true,
        "statuses": queue::waiting_statuses(statuses, reprocess_finished),
        // The owner runs with the directory this module normalised.
        "issues": [],
        "output_directory": output.directory(),
    }))
}

fn poll(stop: bool) -> Result<Value, String> {
    with_driver(|driver| {
        if driver.mode == Mode::Idle {
            return Err("file queue has not started".into());
        }
        driver.stopped = driver.stopped || stop;
        if driver.stopped {
            worker::cancel_active(driver)?;
        }
        let mut wait = false;
        loop {
            match driver.mode {
                Mode::Idle | Mode::Awaiting | Mode::Finished => break,
                Mode::Stopping => {
                    if !drained()? {
                        wait = true;
                        break;
                    }
                    release_temporary(driver)?;
                    driver.events.push(json!({"kind": "stop"}));
                    slots(SlotRequest::Reset)?;
                    driver.mode = Mode::Finished;
                    break;
                }
                Mode::Aborting => {
                    if !drained()? {
                        wait = true;
                        break;
                    }
                    release_temporary(driver)?;
                    driver.events.push(json!({"kind": "abort"}));
                    slots(SlotRequest::Reset)?;
                    driver.mode = Mode::Finished;
                    break;
                }
                Mode::Finishing => {
                    if !drained()? {
                        wait = true;
                        break;
                    }
                    let stopped = driver.stopped;
                    let completed = slots(SlotRequest::Finish { stopped })?
                        .get("completed")
                        .and_then(Value::as_bool)
                        .unwrap_or(false);
                    driver.completed = completed;
                    driver.events.push(json!({"kind": "finish"}));
                    driver.mode = Mode::Finished;
                    break;
                }
                Mode::Advance => {
                    let next = slots(SlotRequest::Next {
                        phase: driver.phase,
                    })?;
                    if next.get("done").and_then(Value::as_bool).unwrap_or(false) {
                        if driver.phase == 2 {
                            driver.mode = Mode::Finishing;
                            continue;
                        }
                        if !drained()? {
                            wait = true;
                            break;
                        }
                        driver.phase += 1;
                        // Force retry only applies while the image phase runs.
                        driver.events.push(json!({
                            "kind": "phase",
                            "phase": driver.phase,
                            "force_retry": driver.phase == 0,
                        }));
                        continue;
                    }
                    let row = next
                        .get("row")
                        .and_then(Value::as_u64)
                        .ok_or("queue row index is missing")?;
                    let row = usize::try_from(row).map_err(|_| "queue row index is too large")?;
                    let run = next
                        .get("run")
                        .and_then(Value::as_bool)
                        .ok_or("queue row eligibility is missing")?;
                    if driver.stopped {
                        // The row is fetched first, then cancelled, like the original loop.
                        if run {
                            let phase = driver.phase;
                            push_preflight(
                                &mut driver.events,
                                PreflightOutcome::Cancelled,
                                phase,
                                row,
                            )?;
                        }
                        driver.mode = Mode::Stopping;
                        continue;
                    }
                    if !run {
                        driver.events.push(json!({"kind": "progress"}));
                        continue;
                    }
                    let source = driver.paths[driver.phase].get(row).cloned();
                    let check = progress::execute(ProgressRequest::Preflight {
                        outcome: PreflightOutcome::CheckWritable,
                        source,
                    })?;
                    if !check
                        .get("proceed")
                        .and_then(Value::as_bool)
                        .unwrap_or(false)
                    {
                        push_status(&mut driver.events, &check, driver.phase, row);
                        continue;
                    }
                    driver.pending = Some(row);
                    driver.mode = Mode::Awaiting;
                    let phase = driver.phase;
                    driver
                        .events
                        .push(json!({"kind": "dispatch", "phase": phase, "row": row}));
                    break;
                }
            }
        }
        Ok(json!({"events": std::mem::take(&mut driver.events), "wait": wait}))
    })
}

fn run(phase: usize, row: usize, stop: bool) -> Result<Value, String> {
    with_driver(|driver| {
        driver.stopped = driver.stopped || stop;
        if driver.mode != Mode::Awaiting || driver.pending != Some(row) || driver.phase != phase {
            return Err("file queue is not awaiting this row".into());
        }
        if driver.stopped {
            // The prepared row never reaches its worker; release its record.
            release_temporary(driver)?;
            driver.prepared = None;
            push_preflight(&mut driver.events, PreflightOutcome::Cancelled, phase, row)?;
            driver.pending = None;
            driver.mode = Mode::Stopping;
            return Ok(json!({"state": "stopped"}));
        }
        let prepared = driver
            .prepared
            .as_ref()
            .is_some_and(|prepared| prepared.phase == phase && prepared.row == row);
        if !prepared {
            let path = driver.paths[phase].get(row).cloned().unwrap_or_default();
            let decision = prepare::prepare(phase, &path, &driver.preparation, &driver.application);
            driver.prepared = Some(PreparedRow {
                phase,
                row,
                decision,
            });
        }
        let decision = driver
            .prepared
            .as_ref()
            .map(|prepared| prepared.decision.clone())
            .ok_or("queue preparation is missing")?;
        match decision {
            Decision::Skip => {
                driver.prepared = None;
                driver.pending = None;
                driver.mode = Mode::Advance;
                push_preflight(&mut driver.events, PreflightOutcome::Skipped, phase, row)?;
                Ok(json!({"state": "idle"}))
            }
            Decision::Fail(notices) => {
                driver.prepared = None;
                driver.pending = None;
                driver.mode = Mode::Advance;
                push_notices(&mut driver.events, notices)?;
                push_preflight(&mut driver.events, PreflightOutcome::Failed, phase, row)?;
                Ok(json!({"state": "idle"}))
            }
            Decision::Fatal(notices) => {
                driver.prepared = None;
                driver.pending = None;
                driver.mode = Mode::Aborting;
                push_notices(&mut driver.events, notices)?;
                Ok(json!({"state": "idle"}))
            }
            Decision::Work(work) => {
                if work.exclusive {
                    if !drained()? {
                        return Ok(json!({"state": "wait"}));
                    }
                    slots(SlotRequest::BeginExclusive { phase, row })?;
                    driver.lease = Some((phase, row));
                } else {
                    let acquired = slots(SlotRequest::Acquire { row })?
                        .get("acquired")
                        .and_then(Value::as_bool)
                        .unwrap_or(false);
                    if !acquired {
                        return Ok(json!({"state": "wait"}));
                    }
                }
                driver.pending = None;
                driver.prepared = None;
                driver.temporary = work.temporary.clone();
                driver.workers.insert(
                    (phase, row),
                    worker::Reservation {
                        worker: work.worker,
                        id: None,
                        cancelled: false,
                    },
                );
                driver.mode = Mode::Advance;
                Ok(json!({
                    "state": "run",
                    "worker": work.worker,
                    "engine": work.engine,
                    // Only a shared row runs on its own counted thread; the
                    // exclusive worker holds the queue while it runs.
                    "parallel": !work.exclusive,
                }))
            }
        }
    })
}

fn report(phase: usize, row: usize, outcome: RowOutcome, stop: bool) -> Result<Value, String> {
    with_driver(|driver| {
        driver.stopped = driver.stopped || stop;
        let reserved = driver.workers.remove(&(phase, row)).is_some();
        if driver.lease == Some((phase, row)) {
            if let Some(temporary) = driver.temporary.take() {
                if let Err(detail) = prepare::remove_temporary(&temporary) {
                    push_notice(
                        &mut driver.events,
                        Notice::TemporaryResolutionRemoveFailed { detail },
                    )?;
                    if outcome == RowOutcome::Finished {
                        slots(SlotRequest::EndExclusive { phase, row })?;
                        driver.lease = None;
                        push_preflight(
                            &mut driver.events,
                            PreflightOutcome::CleanupFailed,
                            phase,
                            row,
                        )?;
                        driver.pending = None;
                        driver.mode = Mode::Aborting;
                        return Ok(json!({}));
                    }
                }
            }
        }
        match outcome {
            RowOutcome::Finished => {
                if driver.lease == Some((phase, row)) {
                    slots(SlotRequest::EndExclusive { phase, row })?;
                    driver.lease = None;
                } else if phase == 0 && reserved {
                    slots(SlotRequest::Release { row })?;
                }
                if driver.pending == Some(row) {
                    driver.pending = None;
                    if driver.mode == Mode::Awaiting {
                        driver.mode = Mode::Advance;
                    }
                }
                if stop && phase == 2 {
                    // A stopped video keeps its row and the queue stops here.
                    driver.mode = Mode::Stopping;
                }
            }
            RowOutcome::Skipped | RowOutcome::Failed => {
                if driver.lease == Some((phase, row)) {
                    slots(SlotRequest::EndExclusive { phase, row })?;
                    driver.lease = None;
                } else if phase == 0 && reserved {
                    slots(SlotRequest::Release { row })?;
                }
                let preflight = if outcome == RowOutcome::Skipped {
                    PreflightOutcome::Skipped
                } else {
                    PreflightOutcome::Failed
                };
                push_preflight(&mut driver.events, preflight, phase, row)?;
                driver.pending = None;
                if driver.mode == Mode::Awaiting {
                    driver.mode = Mode::Advance;
                }
            }
            RowOutcome::Cancelled | RowOutcome::CleanupFailed => {
                if driver.lease == Some((phase, row)) {
                    slots(SlotRequest::EndExclusive { phase, row })?;
                    driver.lease = None;
                } else if phase == 0 && reserved {
                    slots(SlotRequest::Release { row })?;
                }
                if outcome == RowOutcome::Cancelled {
                    push_preflight(&mut driver.events, PreflightOutcome::Cancelled, phase, row)?;
                    driver.mode = Mode::Stopping;
                } else {
                    push_preflight(
                        &mut driver.events,
                        PreflightOutcome::CleanupFailed,
                        phase,
                        row,
                    )?;
                    driver.mode = Mode::Aborting;
                }
                driver.pending = None;
            }
        }
        Ok(json!({}))
    })
}

fn settle(stop: bool) -> Result<Value, String> {
    with_driver(|driver| {
        if driver.mode != Mode::Finished {
            return Err("file queue has not finished".into());
        }
        driver.stopped = driver.stopped || stop;
        Ok(json!({
            "finished": driver.completed && !driver.stopped,
            // A finished queue can be force-retried again.
            "force_retry": true,
        }))
    })
}

fn reset() -> Result<Value, String> {
    reset_for(None)
}

/// Discard the named run only; an old startup cannot reset a newer queue.
pub(crate) fn reset_for(queue_id: Option<&str>) -> Result<Value, String> {
    if !worker::stop_and_wait(queue_id)? {
        return Ok(json!({}));
    }
    with_driver(|driver| {
        if queue_id.is_some() && driver.queue_id.as_deref() != queue_id {
            return Ok(());
        }
        slots(SlotRequest::Reset)?;
        let temporary = driver.temporary.take();
        let latest_epoch = driver.latest_epoch;
        *driver = Driver::default();
        driver.latest_epoch = latest_epoch;
        if let Some(temporary) = temporary {
            prepare::remove_temporary(&temporary)
                .map_err(|detail| format!("temporary resolution removal failed: {detail}"))?;
        }
        Ok(())
    })?;
    Ok(json!({}))
}

pub fn execute(request: DriverRequest, application_directory: &Path) -> Result<Value, String> {
    execute_scoped(request, application_directory, None)
}

pub(crate) fn execute_scoped(
    request: DriverRequest,
    application_directory: &Path,
    queue_id: Option<String>,
) -> Result<Value, String> {
    match request {
        DriverRequest::Start {
            limit,
            statuses,
            reprocess_finished,
            phase_counts,
            paths,
            output,
            preparation,
        } => start(Start {
            limit,
            statuses: &statuses,
            reprocess_finished,
            phase_counts: &phase_counts,
            paths: &paths,
            output: &output,
            preparation,
            application: application_directory,
            queue_id,
        }),
        DriverRequest::Poll { stop } => poll(stop),
        DriverRequest::Advance { stop, animation } => worker::advance(stop, animation),
        DriverRequest::Run { phase, row, stop } => run(phase, row, stop),
        DriverRequest::Submit {
            phase,
            row,
            job,
            stop,
        } => worker::submit(phase, row, job, stop),
        DriverRequest::Reject {
            phase,
            row,
            message,
        } => worker::reject(phase, row, message),
        DriverRequest::Result {
            phase,
            row,
            outcome,
            stop,
        } => report(phase, row, outcome, stop),
        DriverRequest::Settle { stop } => settle(stop),
        DriverRequest::Watch { confirmed } => Ok(json!({"stopped": confirmed || drained()?})),
        DriverRequest::ForceRetry {
            animation_job,
            stop,
            target_queue_id,
        } => retry::force_retry(animation_job, stop, target_queue_id.as_deref()),
        DriverRequest::Stop { target_queue_id } => worker::request_stop(Some(&target_queue_id)),
        DriverRequest::Discard { target_queue_id } => reset_for(Some(&target_queue_id)),
        DriverRequest::Reset => reset(),
    }
}

#[cfg(test)]
mod tests {
    use std::sync::Mutex;

    use serde_json::{json, Value};

    use super::{execute, DriverRequest, RowOutcome};
    use crate::state::queue::output::OutputRequest;
    use crate::state::queue::prepare::Preparation;
    use crate::state::queue::slots;

    // The slot table is a process singleton, so driver tests do not overlap.
    static SERIAL: Mutex<()> = Mutex::new(());

    fn work_directory() -> std::path::PathBuf {
        let directory =
            std::env::temp_dir().join(format!("image2x-queue-driver-{}", std::process::id()));
        std::fs::create_dir_all(&directory).expect("queue test directory");
        directory
    }

    fn source(directory: &std::path::Path, name: &str) -> String {
        let path = directory.join(name);
        // A non-PNG payload keeps the row still while animation detection runs.
        std::fs::write(&path, b"not an animated png").expect("queue test source");
        path.to_string_lossy().into_owned()
    }

    fn preparation() -> Preparation {
        Preparation::default()
    }

    fn start_output(output: OutputRequest, counts: [usize; 3], paths: Vec<Vec<String>>) -> Value {
        let statuses = paths
            .iter()
            .flatten()
            .map(|_| "Waiting".to_owned())
            .collect();
        execute(
            DriverRequest::Start {
                limit: 2,
                statuses,
                reprocess_finished: false,
                phase_counts: counts.to_vec(),
                paths,
                output,
                preparation: preparation(),
            },
            &work_directory(),
        )
        .expect("queue start")
    }

    fn start(
        limit: usize,
        statuses: &[&str],
        counts: [usize; 3],
        paths: Vec<Vec<String>>,
    ) -> Value {
        execute(
            DriverRequest::Start {
                limit,
                statuses: statuses.iter().map(|status| (*status).to_owned()).collect(),
                reprocess_finished: false,
                phase_counts: counts.to_vec(),
                paths,
                output: super::OutputRequest::default(),
                preparation: preparation(),
            },
            &work_directory(),
        )
        .expect("queue start")
    }

    fn poll(stop: bool) -> (Vec<Value>, bool) {
        let data = execute(DriverRequest::Poll { stop }, &work_directory()).expect("queue poll");
        let events = data
            .get("events")
            .and_then(Value::as_array)
            .cloned()
            .unwrap_or_default();
        let wait = data.get("wait").and_then(Value::as_bool).unwrap_or(false);
        (events, wait)
    }

    fn run(phase: usize, row: usize, stop: bool) -> Value {
        execute(DriverRequest::Run { phase, row, stop }, &work_directory()).expect("queue run")
    }

    fn report(phase: usize, row: usize, outcome: RowOutcome, stop: bool) {
        execute(
            DriverRequest::Result {
                phase,
                row,
                outcome,
                stop,
            },
            &work_directory(),
        )
        .expect("queue result");
    }

    fn settle(stop: bool) -> Value {
        execute(DriverRequest::Settle { stop }, &work_directory()).expect("queue settle")
    }

    fn dispatch_of(events: &[Value]) -> Option<(usize, usize)> {
        events.iter().find_map(|event| {
            (event.get("kind").and_then(Value::as_str) == Some("dispatch")).then(|| {
                (
                    event.get("phase").and_then(Value::as_u64).unwrap_or(99) as usize,
                    event.get("row").and_then(Value::as_u64).unwrap_or(99) as usize,
                )
            })
        })
    }

    fn kinds(events: &[Value]) -> Vec<String> {
        events
            .iter()
            .map(|event| {
                event
                    .get("kind")
                    .and_then(Value::as_str)
                    .unwrap_or_default()
                    .to_owned()
            })
            .collect()
    }

    fn reset() {
        execute(DriverRequest::Reset, &work_directory()).expect("queue reset");
    }

    #[test]
    fn stop_watch_follows_the_slot_table() {
        let watch = |confirmed| {
            execute(DriverRequest::Watch { confirmed }, &work_directory())
                .expect("stop watch")
                .get("stopped")
                .and_then(Value::as_bool)
                .expect("stopped flag")
        };
        // An idle queue has no slot held.
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        assert!(watch(false));
        let directory = work_directory();
        start(
            1,
            &["Waiting"],
            [1, 0, 0],
            vec![vec![source(&directory, "one.png")], Vec::new(), Vec::new()],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        assert_eq!(run(0, 0, false)["state"], json!("run"));
        // The held slot keeps the watch waiting until the row is reported.
        assert!(!watch(false));
        assert!(watch(true));
        report(0, 0, RowOutcome::Finished, false);
        assert!(watch(false));
        reset();
    }

    #[test]
    fn rows_dispatch_in_phase_order() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            4,
            &["Waiting", "Waiting", "Waiting", "Waiting"],
            [2, 1, 1],
            vec![
                vec![source(&directory, "one.png"), source(&directory, "two.png")],
                vec![source(&directory, "three.gif")],
                vec![source(&directory, "four.mp4")],
            ],
        );
        let mut order = Vec::new();
        let mut completed = false;
        for _ in 0..16 {
            let (events, _) = poll(false);
            if let Some((phase, row)) = dispatch_of(&events) {
                let claimed = run(phase, row, false);
                assert_eq!(claimed["state"], json!("run"));
                report(phase, row, RowOutcome::Finished, false);
                order.push((phase, row));
            }
            if events
                .iter()
                .any(|event| event.get("kind").and_then(Value::as_str) == Some("finish"))
            {
                completed = true;
                break;
            }
        }
        assert!(completed);
        assert_eq!(order, vec![(0, 0), (0, 1), (1, 0), (2, 0)]);
    }

    #[test]
    fn rows_name_the_worker_the_owner_must_run() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            1,
            &["Waiting", "Waiting", "Waiting"],
            [1, 1, 1],
            vec![
                vec![source(&directory, "one.png")],
                vec![source(&directory, "two.gif")],
                vec![source(&directory, "three.mp4")],
            ],
        );
        let mut workers = Vec::new();
        let mut parallel = Vec::new();
        for _ in 0..8 {
            let (events, _) = poll(false);
            if let Some((phase, row)) = dispatch_of(&events) {
                let claimed = run(phase, row, false);
                assert_eq!(claimed["state"], json!("run"));
                workers.push(claimed["worker"].as_str().unwrap_or_default().to_owned());
                // Only the shared image row holds a counted thread slot.
                parallel.push(claimed["parallel"].as_bool().unwrap_or(false));
                report(phase, row, RowOutcome::Finished, false);
            }
        }
        assert_eq!(
            workers,
            vec![
                "waifu2x-ncnn-vulkan-image",
                "realcugan-ncnn-vulkan-gif",
                "video-waifu-srmd-whole"
            ]
        );
        assert_eq!(parallel, vec![true, false, false]);
    }

    #[test]
    fn unreadable_image_fails_without_running_a_worker() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        let missing = directory.join("missing.png").to_string_lossy().into_owned();
        start(
            2,
            &["Waiting", "Waiting"],
            [2, 0, 0],
            vec![
                vec![missing, source(&directory, "present.png")],
                Vec::new(),
                Vec::new(),
            ],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        let claimed = run(0, 0, false);
        assert_eq!(claimed["state"], json!("idle"));
        let (events, _) = poll(false);
        assert_eq!(kinds(&events), vec!["notice", "status", "dispatch"]);
        assert_eq!(events[0]["code"], json!("apng_inspect"));
        assert_eq!(events[1]["status"], json!("Failed"));
        assert_eq!(dispatch_of(&events), Some((0, 1)));
    }

    #[test]
    fn animation_without_a_runtime_fails_its_row() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            1,
            &["Waiting"],
            [0, 1, 0],
            vec![
                Vec::new(),
                vec![directory.join("loop.apng").to_string_lossy().into_owned()],
                Vec::new(),
            ],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((1, 0)));
        let claimed = run(1, 0, false);
        assert_eq!(claimed["state"], json!("idle"));
        let (events, _) = poll(false);
        assert_eq!(events[0]["kind"], json!("notice"));
        assert_eq!(events[0]["code"], json!("apng_unavailable"));
        assert_eq!(events[1]["kind"], json!("status"));
        assert_eq!(events[1]["status"], json!("Failed"));
        // The row never reaches an animation worker.
        assert!(dispatch_of(&events).is_none());
    }

    #[test]
    fn finished_and_deleted_rows_are_skipped() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            2,
            &[
                "Waiting",
                "Finished",
                "Finished, original file deleted",
                "Waiting",
            ],
            [4, 0, 0],
            vec![
                vec![
                    source(&directory, "one.png"),
                    source(&directory, "two.png"),
                    source(&directory, "three.png"),
                    source(&directory, "four.png"),
                ],
                Vec::new(),
                Vec::new(),
            ],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        // The scheduler reports skipped rows as progress-only rows.
        assert_eq!(run(0, 0, false)["state"], json!("run"));
        report(0, 0, RowOutcome::Finished, false);
        let (events, _) = poll(false);
        // Rows 1 and 2 are finished/deleted: progress only, then row 3.
        assert_eq!(kinds(&events), vec!["progress", "progress", "dispatch"]);
        assert_eq!(dispatch_of(&events), Some((0, 3)));
    }

    #[test]
    fn stop_mid_queue_leaves_remaining_rows_untouched() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            4,
            &["Waiting", "Waiting", "Waiting", "Waiting"],
            [4, 0, 0],
            vec![
                vec![
                    source(&directory, "one.png"),
                    source(&directory, "two.png"),
                    source(&directory, "three.png"),
                    source(&directory, "four.png"),
                ],
                Vec::new(),
                Vec::new(),
            ],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        assert_eq!(run(0, 0, false)["state"], json!("run"));
        report(0, 0, RowOutcome::Finished, false);
        let (events, _) = poll(true);
        // The pending row is cancelled, then the queue stops before rows 2 and 3.
        assert_eq!(kinds(&events), vec!["status", "stop"]);
        assert_eq!(events[0]["row"], json!(1));
        assert_eq!(events[0]["status"], json!("Interrupted"));
        assert_eq!(events[0]["progress"], json!(false));
        let (events, _) = poll(true);
        assert!(events.is_empty());
        assert_eq!(dispatch_of(&events), None);
        assert_eq!(
            slots::execute(slots::SlotRequest::Drain).expect("drain")["drained"],
            json!(true)
        );
    }

    #[test]
    fn slots_return_to_zero_after_the_queue() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            1,
            &["Waiting", "Waiting"],
            [2, 0, 0],
            vec![
                vec![source(&directory, "one.png"), source(&directory, "two.png")],
                Vec::new(),
                Vec::new(),
            ],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        assert_eq!(run(0, 0, false)["state"], json!("run"));
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 1)));
        // The only slot is held by row 0.
        assert_eq!(run(0, 1, false)["state"], json!("wait"));
        report(0, 0, RowOutcome::Finished, false);
        assert_eq!(run(0, 1, false)["state"], json!("run"));
        report(0, 1, RowOutcome::Finished, false);
        let (events, _) = poll(false);
        assert_eq!(
            events.last().and_then(|event| event.get("kind")),
            Some(&json!("finish"))
        );
        assert_eq!(settle(false)["finished"], json!(true));
        assert_eq!(
            slots::execute(slots::SlotRequest::Drain).expect("drain")["drained"],
            json!(true)
        );
        // A new queue can start only when every lease was returned.
        start(
            1,
            &["Waiting"],
            [1, 0, 0],
            vec![vec![source(&directory, "one.png")], Vec::new(), Vec::new()],
        );
    }

    #[test]
    fn cancelled_row_does_not_advance_the_queue() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            1,
            &["Waiting", "Waiting", "Waiting"],
            [3, 0, 0],
            vec![
                vec![
                    source(&directory, "one.png"),
                    source(&directory, "two.png"),
                    source(&directory, "three.png"),
                ],
                Vec::new(),
                Vec::new(),
            ],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        assert_eq!(run(0, 0, false)["state"], json!("run"));
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 1)));
        assert_eq!(run(0, 1, true), json!({"state": "stopped"}));
        // The cancelled row is reported at once; the stop waits for the worker.
        let (events, wait) = poll(true);
        assert_eq!(kinds(&events), vec!["status"]);
        assert_eq!(events[0]["row"], json!(1));
        assert_eq!(events[0]["status"], json!("Interrupted"));
        assert!(wait);
        report(0, 0, RowOutcome::Finished, false);
        let (events, _) = poll(true);
        assert_eq!(kinds(&events), vec!["stop"]);
        // Row 2 is never dispatched.
        assert_eq!(dispatch_of(&events), None);
    }

    #[test]
    fn a_stop_that_races_the_finish_ends_the_queue_stopped() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            1,
            &["Waiting"],
            [1, 0, 0],
            vec![vec![source(&directory, "one.png")], Vec::new(), Vec::new()],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        assert_eq!(run(0, 0, false)["state"], json!("run"));
        report(0, 0, RowOutcome::Finished, false);
        let (events, _) = poll(false);
        assert_eq!(
            events.last().and_then(|event| event.get("kind")),
            Some(&json!("finish"))
        );
        // The user stopped after the last poll had already been sent.
        let settled = settle(true);
        assert_eq!(settled["finished"], json!(false));
        assert_eq!(settled["force_retry"], json!(true));
        reset();
    }

    #[test]
    fn force_retry_ends_with_the_image_phase() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        start(
            1,
            &["Waiting", "Waiting"],
            [1, 1, 0],
            vec![
                vec![source(&directory, "one.png")],
                vec![source(&directory, "two.gif")],
                Vec::new(),
            ],
        );
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 0)));
        assert_eq!(run(0, 0, false)["state"], json!("run"));
        report(0, 0, RowOutcome::Finished, false);
        let (events, _) = poll(false);
        let phase = events
            .iter()
            .find(|event| event["kind"] == json!("phase"))
            .expect("phase event");
        assert_eq!(phase["phase"], json!(1));
        assert_eq!(phase["force_retry"], json!(false));
        reset();
    }

    #[test]
    fn refused_start_names_the_issues_in_display_order_and_changes_nothing() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let refused = start_output(
            OutputRequest {
                enabled: true,
                path: "   ".into(),
            },
            [0, 0, 0],
            vec![Vec::new(), Vec::new(), Vec::new()],
        );
        assert_eq!(
            refused["issues"],
            json!([{"code": "empty_output_path"}, {"code": "empty_file_list"}])
        );
        assert!(refused["output_directory"].is_null());
        // Nothing was taken: the driver still reports an idle queue.
        assert!(execute(DriverRequest::Poll { stop: false }, &work_directory()).is_err());
    }

    #[test]
    fn refused_directory_precedes_the_file_list_issue() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let refused = start_output(
            OutputRequest {
                enabled: true,
                path: work_directory()
                    .join("missing-output")
                    .to_string_lossy()
                    .into_owned(),
            },
            [0, 0, 0],
            vec![Vec::new(), Vec::new(), Vec::new()],
        );
        assert_eq!(refused["issues"][0], json!({"code": "invalid_output_path"}));
        assert_eq!(refused["issues"][1], json!({"code": "empty_file_list"}));
    }

    #[test]
    fn start_returns_the_directory_the_core_normalised() {
        let _serial = SERIAL.lock().unwrap_or_else(|error| error.into_inner());
        reset();
        let directory = work_directory();
        let output = directory.join("out");
        std::fs::create_dir_all(&output).expect("output directory");
        let typed = format!("  {}//", output.display());
        let started = start_output(
            OutputRequest {
                enabled: true,
                path: typed,
            },
            [1, 0, 0],
            vec![vec![source(&directory, "one.png")], Vec::new(), Vec::new()],
        );
        assert_eq!(started["issues"], json!([]));
        assert_eq!(started["output_directory"], json!(output.to_string_lossy()));
        reset();
        // The toggle off leaves the owner's previous directory alone.
        let off = start_output(
            OutputRequest::default(),
            [1, 0, 0],
            vec![vec![source(&directory, "two.png")], Vec::new(), Vec::new()],
        );
        assert!(off["output_directory"].is_null());
        reset();
    }
}
