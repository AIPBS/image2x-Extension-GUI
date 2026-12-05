//! Bounded, generation-scoped progress watches.

use std::sync::{Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

use crate::files::file_service::{self, FileOperation};

#[derive(Debug, Deserialize)]
#[serde(tag = "operation", rename_all = "snake_case")]
pub enum WatchRequest {
    Start {
        generation: u64,
        path: String,
        #[serde(default)]
        total: Option<i32>,
    },
    Next {
        generation: u64,
    },
    Cancel {
        generation: u64,
    },
}

#[derive(Default)]
struct WatchState {
    generation: u64,
    active: bool,
    path: String,
    previous: i64,
    total: i32,
}

static STATE: OnceLock<Mutex<WatchState>> = OnceLock::new();

fn state() -> Result<std::sync::MutexGuard<'static, WatchState>, String> {
    STATE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "progress watch lock poisoned".into())
}

fn active(generation: u64) -> Result<bool, String> {
    let state = state()?;
    Ok(state.active && state.generation == generation)
}

pub fn execute(request: WatchRequest) -> Result<Value, String> {
    match request {
        WatchRequest::Start {
            generation,
            path,
            total,
        } => {
            if generation == 0 || path.is_empty() {
                return Err("invalid progress watch".into());
            }
            let mut state = state()?;
            if generation <= state.generation {
                return Ok(json!({"active": false}));
            }
            *state = WatchState {
                generation,
                active: true,
                path,
                previous: 0,
                total: total.unwrap_or(-1),
            };
            Ok(json!({"active": true}))
        }
        WatchRequest::Cancel { generation } => {
            let mut state = state()?;
            if state.generation == generation {
                state.active = false;
            }
            Ok(json!({}))
        }
        WatchRequest::Next { generation } => {
            let deadline = Instant::now() + Duration::from_millis(2300);
            while Instant::now() < deadline {
                if !active(generation)? {
                    return Ok(json!({"active": false}));
                }
                thread::sleep(
                    Duration::from_millis(50)
                        .min(deadline.saturating_duration_since(Instant::now())),
                );
            }
            let path = {
                let state = state()?;
                if !state.active || state.generation != generation {
                    return Ok(json!({"active": false}));
                }
                state.path.clone()
            };
            // The registry lock never spans the filesystem scan; cancel can proceed.
            let result = file_service::execute(&FileOperation::ProgressFileCount { path })
                .map_err(|error| error.to_string())?;
            let count = result
                .get("count")
                .and_then(Value::as_i64)
                .ok_or("invalid progress count")?;
            let mut state = state()?;
            if !state.active || state.generation != generation {
                return Ok(json!({"active": false}));
            }
            let changed = count != state.previous;
            state.previous = count;
            let action = if state.total < 0 {
                "progress"
            } else if changed {
                "log"
            } else {
                "none"
            };
            Ok(json!({"active": true, "count": count, "changed": changed,
                      "action": action, "total": state.total}))
        }
    }
}
