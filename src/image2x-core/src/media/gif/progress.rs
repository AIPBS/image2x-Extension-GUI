//! Job-scoped progress snapshots for private GIF workspaces.
use serde_json::{json, Value};
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::{Mutex, OnceLock};

#[derive(Clone)]
struct State {
    output: PathBuf,
    pass: usize,
    total: usize,
}

static ACTIVE: OnceLock<Mutex<HashMap<String, State>>> = OnceLock::new();

pub(crate) struct Lease(String);

impl Lease {
    pub(crate) fn register(id: &str, workspace: PathBuf, total: usize) -> Result<Self, String> {
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "GIF progress registry is poisoned")?;
        if active.contains_key(id) {
            return Err("GIF progress is already active".into());
        }
        active.insert(
            id.to_owned(),
            State {
                output: workspace.join("engine-pass-0"),
                pass: 0,
                total,
            },
        );
        Ok(Self(id.to_owned()))
    }

    pub(crate) fn pass(&self, pass: usize, output: &std::path::Path) -> Result<(), String> {
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "GIF progress registry is poisoned")?;
        let state = active
            .get_mut(&self.0)
            .ok_or("GIF progress is unavailable")?;
        state.pass = pass;
        state.output = output.to_owned();
        Ok(())
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        // The registry lock never spans directory I/O or a child process.
        if let Some(registry) = ACTIVE.get() {
            if let Ok(mut active) = registry.lock() {
                active.remove(&self.0);
            }
        }
    }
}

pub(crate) fn poll(id: &str) -> Result<Value, String> {
    let state = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "GIF progress registry is poisoned")?
        .get(id)
        .cloned();
    let Some(state) = state else {
        return Ok(json!({"active": false}));
    };
    let count = crate::engines::frame::pass::progress::count(&state.output)?;
    let active = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "GIF progress registry is poisoned")?;
    if !active
        .get(id)
        .is_some_and(|current| current.pass == state.pass && current.output == state.output)
    {
        return Ok(json!({"active": false}));
    }
    Ok(
        json!({"active": true, "pass": state.pass, "completed": count.min(state.total as u64), "total": state.total}),
    )
}
