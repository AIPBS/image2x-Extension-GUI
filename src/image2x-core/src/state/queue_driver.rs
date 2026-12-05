// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Queue orchestration: eligibility, order, worker slots, stop points and events.
//!
//! The driver owns the work-list order and the worker leases. The Qt owner
//! renders the emitted events and still executes every single row.

use std::sync::{Mutex, OnceLock};

use serde::Deserialize;
use serde_json::{json, Value};

use super::queue;
use super::queue_progress::{self, PreflightOutcome, ProgressRequest};
use super::queue_slots::{self, PlannedRow, SlotRequest};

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
    },
    Poll {
        #[serde(default)]
        stop: bool,
    },
    Run {
        phase: usize,
        row: usize,
        exclusive: bool,
        #[serde(default)]
        stop: bool,
    },
    Result {
        phase: usize,
        row: usize,
        outcome: RowOutcome,
        #[serde(default)]
        stop: bool,
    },
    Reset,
}

/// What the Qt owner did with a dispatched row.
#[derive(Clone, Copy, Debug, PartialEq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum RowOutcome {
    Finished,
    Skipped,
    Failed,
    Cancelled,
    CleanupFailed,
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

#[derive(Default)]
struct Driver {
    mode: Mode,
    phase: usize,
    paths: Vec<Vec<String>>,
    // The dispatched row the Qt owner has not reported yet.
    pending: Option<usize>,
    lease: Option<(usize, usize)>,
    stopped: bool,
    events: Vec<Value>,
}

static DRIVER: OnceLock<Mutex<Driver>> = OnceLock::new();

fn slots(request: SlotRequest) -> Result<Value, String> {
    queue_slots::execute(request)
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
    let data = queue_progress::execute(ProgressRequest::Preflight {
        outcome,
        source: None,
    })?;
    push_status(events, &data, phase, row);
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

fn start(
    limit: usize,
    statuses: &[String],
    reprocess_finished: bool,
    phase_counts: &[usize],
    paths: &[Vec<String>],
) -> Result<Value, String> {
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
    slots(SlotRequest::Start { limit })?;
    if let Err(message) = slots(SlotRequest::Configure { phases: rows }) {
        let _ = slots(SlotRequest::Reset);
        return Err(message);
    }
    with_driver(|driver| {
        *driver = Driver {
            mode: Mode::Advance,
            paths: paths.to_vec(),
            ..Driver::default()
        };
        Ok(())
    })?;
    Ok(json!({
        "initial_count": initial_count,
        "scheduled": scheduled,
        "phases": phases,
        "progress_max": statuses.len(),
        "statuses": queue::waiting_statuses(statuses, reprocess_finished),
    }))
}

fn poll(stop: bool) -> Result<Value, String> {
    with_driver(|driver| {
        if driver.mode == Mode::Idle {
            return Err("file queue has not started".into());
        }
        driver.stopped = driver.stopped || stop;
        let mut wait = false;
        loop {
            match driver.mode {
                Mode::Idle | Mode::Awaiting | Mode::Finished => break,
                Mode::Stopping => {
                    if !drained()? {
                        wait = true;
                        break;
                    }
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
                    driver
                        .events
                        .push(json!({"kind": "finish", "completed": completed}));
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
                        driver
                            .events
                            .push(json!({"kind": "phase", "phase": driver.phase}));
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
                    let check = queue_progress::execute(ProgressRequest::Preflight {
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

fn run(phase: usize, row: usize, exclusive: bool, stop: bool) -> Result<Value, String> {
    with_driver(|driver| {
        driver.stopped = driver.stopped || stop;
        if driver.mode != Mode::Awaiting || driver.pending != Some(row) || driver.phase != phase {
            return Err("file queue is not awaiting this row".into());
        }
        if driver.stopped {
            // The cancelled row is reported now; the stop event waits for the workers.
            push_preflight(&mut driver.events, PreflightOutcome::Cancelled, phase, row)?;
            driver.pending = None;
            driver.mode = Mode::Stopping;
            return Ok(json!({"ready": false, "stopped": true}));
        }
        if exclusive {
            if !drained()? {
                return Ok(json!({"ready": false, "stopped": false}));
            }
            slots(SlotRequest::BeginExclusive { phase, row })?;
            driver.lease = Some((phase, row));
        } else {
            let acquired = slots(SlotRequest::Acquire { row })?
                .get("acquired")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            if !acquired {
                return Ok(json!({"ready": false, "stopped": false}));
            }
        }
        driver.pending = None;
        driver.mode = Mode::Advance;
        Ok(json!({"ready": true, "stopped": false}))
    })
}

fn report(phase: usize, row: usize, outcome: RowOutcome, stop: bool) -> Result<Value, String> {
    with_driver(|driver| {
        driver.stopped = driver.stopped || stop;
        match outcome {
            RowOutcome::Finished => {
                if driver.lease == Some((phase, row)) {
                    slots(SlotRequest::EndExclusive { phase, row })?;
                    driver.lease = None;
                } else if phase == 0 {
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

fn reset() -> Result<Value, String> {
    slots(SlotRequest::Reset)?;
    with_driver(|driver| {
        *driver = Driver::default();
        Ok(())
    })?;
    Ok(json!({}))
}

pub fn execute(request: DriverRequest) -> Result<Value, String> {
    match request {
        DriverRequest::Start {
            limit,
            statuses,
            reprocess_finished,
            phase_counts,
            paths,
        } => start(limit, &statuses, reprocess_finished, &phase_counts, &paths),
        DriverRequest::Poll { stop } => poll(stop),
        DriverRequest::Run {
            phase,
            row,
            exclusive,
            stop,
        } => run(phase, row, exclusive, stop),
        DriverRequest::Result {
            phase,
            row,
            outcome,
            stop,
        } => report(phase, row, outcome, stop),
        DriverRequest::Reset => reset(),
    }
}

#[cfg(test)]
mod tests {
    use std::sync::Mutex;

    use serde_json::{json, Value};

    use super::{execute, DriverRequest, RowOutcome};
    use crate::state::queue_slots;

    // The slot table is a process singleton, so driver tests do not overlap.
    static SERIAL: Mutex<()> = Mutex::new(());

    fn work_directory() -> std::path::PathBuf {
        let directory =
            std::env::temp_dir().join(format!("image2x-queue-driver-{}", std::process::id()));
        std::fs::create_dir_all(&directory).expect("queue test directory");
        directory
    }

    fn source(directory: &std::path::Path, name: &str) -> String {
        directory.join(name).to_string_lossy().into_owned()
    }

    fn start(
        limit: usize,
        statuses: &[&str],
        counts: [usize; 3],
        paths: Vec<Vec<String>>,
    ) -> Value {
        execute(DriverRequest::Start {
            limit,
            statuses: statuses.iter().map(|status| (*status).to_owned()).collect(),
            reprocess_finished: false,
            phase_counts: counts.to_vec(),
            paths,
        })
        .expect("queue start")
    }

    fn poll(stop: bool) -> (Vec<Value>, bool) {
        let data = execute(DriverRequest::Poll { stop }).expect("queue poll");
        let events = data
            .get("events")
            .and_then(Value::as_array)
            .cloned()
            .unwrap_or_default();
        let wait = data.get("wait").and_then(Value::as_bool).unwrap_or(false);
        (events, wait)
    }

    fn run(phase: usize, row: usize, exclusive: bool, stop: bool) -> Value {
        execute(DriverRequest::Run {
            phase,
            row,
            exclusive,
            stop,
        })
        .expect("queue run")
    }

    fn report(phase: usize, row: usize, outcome: RowOutcome, stop: bool) {
        execute(DriverRequest::Result {
            phase,
            row,
            outcome,
            stop,
        })
        .expect("queue result");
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
        execute(DriverRequest::Reset).expect("queue reset");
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
                assert!(run(phase, row, phase != 0, false)["ready"]
                    .as_bool()
                    .unwrap_or(false));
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
        assert_eq!(run(0, 0, false, false)["ready"], json!(true));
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
        assert_eq!(run(0, 0, false, false)["ready"], json!(true));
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
            queue_slots::execute(queue_slots::SlotRequest::Drain).expect("drain")["drained"],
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
        assert_eq!(run(0, 0, false, false)["ready"], json!(true));
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 1)));
        // The only slot is held by row 0.
        assert_eq!(run(0, 1, false, false)["ready"], json!(false));
        report(0, 0, RowOutcome::Finished, false);
        assert_eq!(run(0, 1, false, false)["ready"], json!(true));
        report(0, 1, RowOutcome::Finished, false);
        let (events, _) = poll(false);
        assert_eq!(
            events.last().and_then(|event| event.get("kind")),
            Some(&json!("finish"))
        );
        assert_eq!(events.last().unwrap()["completed"], json!(true));
        assert_eq!(
            queue_slots::execute(queue_slots::SlotRequest::Drain).expect("drain")["drained"],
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
        assert_eq!(run(0, 0, false, false)["ready"], json!(true));
        let (events, _) = poll(false);
        assert_eq!(dispatch_of(&events), Some((0, 1)));
        assert_eq!(
            run(0, 1, false, true),
            json!({"ready": false, "stopped": true})
        );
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
}
