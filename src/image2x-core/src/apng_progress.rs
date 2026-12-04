//! Job-scoped progress snapshots for private APNG workspaces.
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::{Mutex, OnceLock};
use serde_json::{json, Value};

#[derive(Clone)]
struct State {
    output: Option<PathBuf>,
    pass: usize,
    passes: usize,
    attempt: u64,
    frames: usize,
    complete: bool,
}

static ACTIVE: OnceLock<Mutex<HashMap<String, State>>> = OnceLock::new();

pub(crate) struct Lease(String);

impl Lease {
    pub(crate) fn register(id: &str, frames: usize) -> Result<Self, String> {
        let mut active = ACTIVE.get_or_init(Default::default).lock()
            .map_err(|_| "APNG progress registry is poisoned")?;
        if active.contains_key(id) { return Err("APNG progress is already active".into()); }
        active.insert(id.to_owned(), State { output: None, pass: 0, passes: 0, attempt: 0, frames, complete: false });
        Ok(Self(id.to_owned()))
    }

    pub(crate) fn pass(&self, pass: usize, passes: usize, attempt: u64, output: &std::path::Path, complete: bool) -> Result<(), String> {
        let mut active = ACTIVE.get_or_init(Default::default).lock()
            .map_err(|_| "APNG progress registry is poisoned")?;
        let state = active.get_mut(&self.0).ok_or("APNG progress is unavailable")?;
        if passes == 0 || pass >= passes || attempt == 0
            || state.frames.checked_mul(passes).is_none() {
            return Err("invalid APNG progress".into());
        }
        state.pass = pass;
        state.passes = passes;
        state.attempt = attempt;
        state.output = Some(output.to_owned());
        state.complete = complete;
        Ok(())
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        // The registry lock never spans directory I/O or a child process.
        if let Some(registry) = ACTIVE.get() {
            if let Ok(mut active) = registry.lock() { active.remove(&self.0); }
        }
    }
}

pub(crate) fn poll(id: &str) -> Result<Value, String> {
    let state = ACTIVE.get_or_init(Default::default).lock()
        .map_err(|_| "APNG progress registry is poisoned")?.get(id).cloned();
    let Some(state) = state else { return Ok(json!({"active": false})); };
    let Some(path) = state.output.as_ref() else { return Ok(json!({"active": false})); };
    let count = match std::fs::read_dir(path) {
        Ok(entries) => {
            let mut count = 0;
            for entry in entries {
                let entry = entry.map_err(|e| format!("APNG progress: {e}"))?;
                if entry.file_type().map_err(|e| format!("APNG progress: {e}"))?.is_file()
                    && entry.path().extension().is_some_and(|ext| ext.eq_ignore_ascii_case("png")) {
                    count += 1;
                }
            }
            count
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => 0,
        Err(e) => return Err(format!("APNG progress: {e}")),
    };
    let active = ACTIVE.get_or_init(Default::default).lock()
        .map_err(|_| "APNG progress registry is poisoned")?;
    let Some(current) = active.get(id) else { return Ok(json!({"active": false})); };
    if current.pass != state.pass || current.attempt != state.attempt {
        return Ok(json!({"active": false}));
    }
    let finished = if current.complete { state.frames } else { count.min(state.frames) };
    Ok(json!({"active": true, "pass": state.pass, "passes": state.passes,
        "attempt": state.attempt, "completed": state.pass * state.frames + finished,
        "total": state.passes * state.frames}))
}
