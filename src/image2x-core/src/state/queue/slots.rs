//! Per-run image worker slots. Model processes remain owned by Qt workers.

use std::collections::HashSet;
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex, OnceLock};

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum SlotRequest {
    Start { limit: usize },
    Configure { phases: Vec<Vec<PlannedRow>> },
    Next { phase: usize },
    BeginExclusive { phase: usize, row: usize },
    EndExclusive { phase: usize, row: usize },
    Acquire { row: usize },
    Release { row: usize },
    Drain,
    Finish { stopped: bool },
    Reset,
}

#[derive(Debug, Deserialize)]
pub struct PlannedRow {
    pub(crate) row: usize,
    pub(crate) run: bool,
}

#[derive(Default)]
struct Slots {
    limit: usize,
    active: HashSet<usize>,
    issued: HashSet<usize>,
    phases: Vec<Vec<PlannedRow>>,
    cursors: [usize; 3],
    last_row: Option<(usize, usize, bool)>,
    exclusive: Option<(usize, usize)>,
    interpolation_reduced: Arc<AtomicBool>,
}

static SLOTS: OnceLock<Mutex<Slots>> = OnceLock::new();

/// Share thread reduction only with the video currently reserved by this queue.
pub(crate) fn interpolation_state(row: usize) -> Result<Arc<AtomicBool>, String> {
    // The lock covers ownership lookup only; the flag outlives the queue lock.
    let slots = SLOTS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "queue slot lock is poisoned")?;
    if slots.limit == 0 || slots.exclusive != Some((2, row)) {
        return Err("video row does not own the queue".into());
    }
    Ok(Arc::clone(&slots.interpolation_reduced))
}

pub fn execute(request: SlotRequest) -> Result<Value, String> {
    // The lock covers slot bookkeeping only, never a Qt worker or child process.
    let mut slots = SLOTS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "queue slot lock is poisoned")?;
    match request {
        SlotRequest::Start { limit } => {
            if limit == 0 {
                return Err("queue worker limit must be positive".into());
            }
            if !slots.active.is_empty() || slots.exclusive.is_some() {
                return Err("previous queue workers have not released their slots".into());
            }
            slots.limit = limit;
            slots.phases.clear();
            slots.cursors = [0; 3];
            slots.issued.clear();
            slots.last_row = None;
            slots.exclusive = None;
            slots.interpolation_reduced = Arc::new(AtomicBool::new(false));
            Ok(json!({}))
        }
        SlotRequest::Configure { phases } => {
            if slots.limit == 0 || !slots.phases.is_empty() || phases.len() != 3 {
                return Err("queue cannot be configured".into());
            }
            for rows in &phases {
                if rows.iter().enumerate().any(|(index, row)| index != row.row) {
                    return Err("queue rows are not ordered".into());
                }
            }
            slots.phases = phases;
            Ok(json!({}))
        }
        SlotRequest::Next { phase } => {
            if slots.phases.len() != 3 || phase >= 3 {
                return Err("queue phase is not configured".into());
            }
            if slots.exclusive.is_some() {
                return Err("queue worker has not finished".into());
            }
            if (0..phase).any(|index| slots.cursors[index] != slots.phases[index].len()) {
                return Err("previous queue phase is incomplete".into());
            }
            if phase > 0 && !slots.active.is_empty() {
                return Err("image workers have not finished".into());
            }
            let index = slots.cursors[phase];
            if index == slots.phases[phase].len() {
                return Ok(json!({"done": true}));
            }
            let row = &slots.phases[phase][index];
            let result = json!({"done": false, "row": row.row, "run": row.run});
            let run = row.run;
            if phase == 0 && row.run {
                slots.issued.insert(index);
            }
            slots.last_row = Some((phase, index, run));
            slots.cursors[phase] += 1;
            Ok(result)
        }
        SlotRequest::BeginExclusive { phase, row } => {
            if slots.last_row != Some((phase, row, true))
                || slots.exclusive.is_some()
                || !slots.active.is_empty()
            {
                return Err("queue cannot start exclusive worker".into());
            }
            slots.exclusive = Some((phase, row));
            Ok(json!({}))
        }
        SlotRequest::EndExclusive { phase, row } => {
            if slots.exclusive != Some((phase, row)) {
                return Err("exclusive queue worker does not match".into());
            }
            slots.exclusive = None;
            Ok(json!({}))
        }
        SlotRequest::Acquire { row } => {
            if slots.limit == 0 {
                return Err("queue slots have not been initialized".into());
            }
            if !slots.issued.contains(&row) || slots.exclusive.is_some() {
                return Err("image row has not been scheduled".into());
            }
            let acquired = slots.active.contains(&row) || slots.active.len() < slots.limit;
            if acquired {
                slots.active.insert(row);
            }
            Ok(json!({"acquired": acquired}))
        }
        SlotRequest::Release { row } => {
            if !slots.active.remove(&row) {
                return Err("queue worker does not own a slot".into());
            }
            slots.issued.remove(&row);
            Ok(json!({}))
        }
        SlotRequest::Drain => {
            Ok(json!({"drained": slots.active.is_empty() && slots.exclusive.is_none()}))
        }
        SlotRequest::Finish { stopped } => {
            if !slots.active.is_empty() || slots.exclusive.is_some() {
                return Err("queue cannot finish while workers are active".into());
            }
            if !stopped
                && (slots.phases.len() != 3
                    || (0..3).any(|index| slots.cursors[index] != slots.phases[index].len()))
            {
                return Err("queue still has unprocessed rows".into());
            }
            slots.limit = 0;
            slots.interpolation_reduced = Arc::new(AtomicBool::new(false));
            Ok(json!({"completed": !stopped}))
        }
        SlotRequest::Reset => {
            // The caller must join all workers before discarding ambiguous leases.
            slots.active.clear();
            slots.issued.clear();
            slots.limit = 0;
            slots.phases.clear();
            slots.last_row = None;
            slots.exclusive = None;
            slots.interpolation_reduced = Arc::new(AtomicBool::new(false));
            Ok(json!({}))
        }
    }
}
