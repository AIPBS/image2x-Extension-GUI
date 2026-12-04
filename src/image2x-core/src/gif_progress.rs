//! Job-scoped progress snapshots for private GIF workspaces.
use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::{Mutex, OnceLock};
use serde_json::{json, Value};

#[derive(Clone)]
struct State {
    workspace: PathBuf,
    pass: usize,
    total: usize,
}

static ACTIVE: OnceLock<Mutex<HashMap<String, State>>> = OnceLock::new();

pub(crate) struct Lease(String);

impl Lease {
    pub(crate) fn register(id: &str, workspace: PathBuf, total: usize) -> Result<Self, String> {
        let mut active = ACTIVE.get_or_init(Default::default).lock()
            .map_err(|_| "GIF progress registry is poisoned")?;
        if active.contains_key(id) { return Err("GIF progress is already active".into()); }
        active.insert(id.to_owned(), State { workspace, pass: 0, total });
        Ok(Self(id.to_owned()))
    }

    pub(crate) fn pass(&self, pass: usize) -> Result<(), String> {
        let mut active = ACTIVE.get_or_init(Default::default).lock()
            .map_err(|_| "GIF progress registry is poisoned")?;
        active.get_mut(&self.0).ok_or("GIF progress is unavailable")?.pass = pass;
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
        .map_err(|_| "GIF progress registry is poisoned")?.get(id).cloned();
    let Some(state) = state else { return Ok(json!({"active": false})); };
    let path = state.workspace.join(format!("engine-pass-{}", state.pass));
    let count = match std::fs::read_dir(path) {
        Ok(entries) => {
            let mut count = 0;
            for entry in entries {
                let entry = entry.map_err(|e| format!("GIF progress: {e}"))?;
                if entry.file_type().map_err(|e| format!("GIF progress: {e}"))?.is_file()
                    && entry.path().extension().is_some_and(|ext| ext.eq_ignore_ascii_case("png")) {
                    count += 1;
                }
            }
            count
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => 0,
        Err(e) => return Err(format!("GIF progress: {e}")),
    };
    Ok(json!({"active": true, "pass": state.pass, "completed": count.min(state.total), "total": state.total}))
}
