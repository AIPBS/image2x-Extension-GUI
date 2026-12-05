//! Ordered current-file progress sessions, retained until the backend exits.
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

use super::Rejection;
use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};

#[derive(Debug, Deserialize)]
pub struct Request {
    session: String,
    sequence: u64,
    generation: u64,
    #[serde(flatten)]
    action: Action,
}

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
enum Action {
    Start {
        total: i32,
        #[serde(default)]
        nested: bool,
        #[serde(default)]
        parent: Option<u64>,
    },
    Restore {
        item: u64,
        active: bool,
        total: i32,
        finished: i32,
        elapsed: u64,
        changed: bool,
        eta: u64,
        #[serde(default)]
        stack: Vec<Frame>,
    },
    Resume,
    Stop {
        #[serde(default)]
        force: bool,
    },
    Add {
        amount: i32,
    },
    Set {
        finished: i32,
    },
    Tick,
}

#[derive(Default)]
struct State {
    sequence: u64,
    item: u64,
    active: bool,
    total: i32,
    finished: i32,
    elapsed: u64,
    changed: bool,
    eta: u64,
    last: Value,
    stack: Vec<Frame>,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
struct Frame {
    item: u64,
    active: bool,
    total: i32,
    finished: i32,
    elapsed: u64,
    changed: bool,
    eta: u64,
}

static SESSIONS: OnceLock<Mutex<HashMap<String, State>>> = OnceLock::new();

pub fn execute(request: Request) -> Result<Value, Rejection> {
    // A refused restore leaves the owner queue unusable; anything else can be replayed.
    let abandon = matches!(&request.action, Action::Restore { .. });
    apply(request).map_err(|mut rejection| {
        rejection.abandon = abandon;
        rejection
    })
}

fn apply(request: Request) -> Result<Value, Rejection> {
    if request.session.is_empty() || request.sequence == 0 {
        return Err("invalid current-file progress session".into());
    }
    // The lock protects only this transition; no I/O occurs while it is held.
    let mut sessions = SESSIONS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "current-file progress state is poisoned")?;
    let state = sessions.entry(request.session).or_default();
    if request.sequence == state.sequence {
        return Ok(state.last.clone());
    }
    if Some(request.sequence) != state.sequence.checked_add(1) {
        return Err(Rejection::recovered(
            "current-file progress sequence is out of order",
        ));
    }
    let mut available = false;
    match request.action {
        Action::Start {
            total,
            nested,
            parent,
        } => {
            if total < 0 {
                return Err("negative current-file total".into());
            }
            let nested = match parent {
                Some(0) => false,
                Some(parent) => {
                    if !state.active || state.item != parent {
                        return Err("current-file parent does not match".into());
                    }
                    true
                }
                None => nested,
            };
            if nested {
                state.stack.push(Frame {
                    item: state.item,
                    active: state.active,
                    total: state.total,
                    finished: state.finished,
                    elapsed: state.elapsed,
                    changed: state.changed,
                    eta: state.eta,
                });
            } else {
                state.stack.clear();
            }
            state.active = true;
            state.item = request.generation;
            state.total = total;
            state.finished = 0;
            state.elapsed = 0;
            state.changed = false;
            state.eta = 0;
        }
        Action::Restore {
            item,
            active,
            total,
            finished,
            elapsed,
            changed,
            eta,
            stack,
        } => {
            if total < 0
                || finished < 0
                || stack
                    .iter()
                    .any(|frame| frame.total < 0 || frame.finished < 0)
            {
                return Err("invalid current-file progress snapshot".into());
            }
            state.active = active;
            state.item = item;
            state.total = total;
            state.finished = finished;
            state.elapsed = elapsed;
            state.changed = changed;
            state.eta = eta;
            state.stack = stack;
        }
        Action::Resume => {
            if state.stack.last().map(|frame| frame.item) != Some(request.generation) {
                return Err("current-file parent does not match".into());
            }
            let frame = state.stack.pop().ok_or("no parent current-file progress")?;
            state.item = frame.item;
            state.active = frame.active;
            state.total = frame.total;
            state.finished = frame.finished;
            state.elapsed = frame.elapsed;
            state.changed = frame.changed;
            state.eta = frame.eta;
            available = frame.finished > 0 && frame.total > 0;
        }
        Action::Stop { force } => {
            if !force && state.active && state.item != request.generation {
                return Err("current-file item does not match".into());
            }
            state.active = false;
            state.stack.clear();
        }
        Action::Add { amount } => {
            if amount < 0 {
                return Err("negative progress increment".into());
            }
            if state.item == request.generation {
                state.finished = state
                    .finished
                    .checked_add(amount)
                    .ok_or("current-file progress overflow")?;
                state.changed = true;
            } else if let Some(frame) = state
                .stack
                .iter_mut()
                .find(|frame| frame.item == request.generation)
            {
                frame.finished = frame
                    .finished
                    .checked_add(amount)
                    .ok_or("current-file progress overflow")?;
                frame.changed = true;
            } else {
                return Err("current-file item is no longer active".into());
            }
        }
        Action::Set { finished } => {
            if finished < 0 {
                return Err("negative current-file progress".into());
            }
            if state.item == request.generation {
                state.finished = finished;
                state.changed = true;
            } else if let Some(frame) = state
                .stack
                .iter_mut()
                .find(|frame| frame.item == request.generation)
            {
                frame.finished = finished;
                frame.changed = true;
            } else {
                return Err("current-file item is no longer active".into());
            }
        }
        Action::Tick if state.active => {
            if state.item != request.generation {
                return Err("current-file item does not match".into());
            }
            state.elapsed = state
                .elapsed
                .checked_add(1)
                .ok_or("elapsed time overflow")?;
            if state.finished > 0 && state.total > 0 {
                available = true;
                if state.changed {
                    let remaining = (state.total - state.finished).max(0) as u128;
                    state.eta = (u128::from(state.elapsed) * remaining / state.finished as u128)
                        .try_into()
                        .map_err(|_| "remaining time overflow")?;
                    state.changed = false;
                } else if state.eta > 1 {
                    state.eta -= 1;
                }
            }
        }
        Action::Tick => {}
    }
    state.sequence = request.sequence;
    state.last = json!({"item": state.item, "active": state.active, "total": state.total, "finished": state.finished,
                        "elapsed": state.elapsed, "changed": state.changed, "stack": state.stack,
                        "available": available, "eta": state.eta});
    Ok(state.last.clone())
}
