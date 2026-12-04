//! Ordered current-file progress sessions, retained until the backend exits.
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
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

pub fn execute(request: Request) -> Result<Value, String> {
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
        return Err("current-file progress sequence is out of order".into());
    }
    let mut available = false;
    match request.action {
        Action::Start { total, nested, parent } => {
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
