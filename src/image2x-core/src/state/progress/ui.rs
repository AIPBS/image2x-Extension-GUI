//! Ordered progress state and background-mode policy for one UI session.
use serde::Deserialize;
use serde_json::{json, Value};

use super::Rejection;
use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};

#[derive(Debug, Deserialize)]
pub struct Request {
    session: String,
    sequence: u64,
    #[serde(flatten)]
    action: Action,
}
#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
enum Action {
    Reset { total: u64 },
    Restore { total: u64, finished: u64 },
    Advance,
    Complete { total: u64 },
    Estimate { elapsed: u64 },
    Background,
}
#[derive(Default)]
struct State {
    sequence: u64,
    total: u64,
    finished: u64,
    changed: bool,
    eta: u64,
    last: Value,
}
// Each session remains available for idempotent replay until the backend exits.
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
        return Err("invalid progress session".into());
    }
    // This lock protects only state transitions; no I/O or callbacks run while held.
    let mut sessions = SESSIONS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "progress state is poisoned")?;
    let state = sessions.entry(request.session).or_default();
    if request.sequence == state.sequence {
        return Ok(state.last.clone());
    }
    if Some(request.sequence) != state.sequence.checked_add(1) {
        return Err(Rejection::recovered("progress sequence is out of order"));
    }
    let result = match request.action {
        Action::Reset { total } => {
            state.total = total;
            state.finished = 0;
            state.changed = false;
            state.eta = 0;
            json!({"action":"reset", "current":0, "total":total})
        }
        Action::Restore { total, finished } => {
            if finished > i32::MAX as u64 || total > i32::MAX as u64 {
                return Err("progress exceeds display range".into());
            }
            state.total = total;
            state.finished = finished;
            state.changed = true;
            state.eta = 0;
            json!({"action":"restore", "current":finished, "total":total})
        }
        Action::Advance => {
            state.finished = state
                .finished
                .checked_add(1)
                .filter(|v| *v <= i32::MAX as u64)
                .ok_or("progress overflow")?;
            state.changed = true;
            json!({"action":"advance", "current":state.finished, "total":state.total})
        }
        Action::Complete { total } => {
            state.total = total;
            state.finished = total;
            state.changed = true;
            state.eta = 0;
            json!({"action":"complete", "current":total, "total":total})
        }
        Action::Estimate { elapsed } => {
            if elapsed == 0 || state.finished == 0 || state.total == 0 {
                json!({"action":"estimate", "available":false})
            } else {
                if state.changed {
                    state.eta = (u128::from(elapsed)
                        * u128::from(state.total.saturating_sub(state.finished))
                        / u128::from(state.finished))
                    .try_into()
                    .map_err(|_| "remaining time overflow")?;
                    state.changed = false;
                } else if state.eta > 1 {
                    state.eta -= 1;
                }
                json!({"action":"estimate", "available":true, "eta":state.eta})
            }
        }
        Action::Background => {
            json!({"action":"background", "image":1, "gif":1, "video":1, "interpolation":1})
        }
    };
    state.sequence = request.sequence;
    state.last = result.clone();
    Ok(result)
}
