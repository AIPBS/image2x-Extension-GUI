//! Resolution records and replay journal for one live UI session.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};
use std::time::{SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Record {
    pub fullpath: String,
    pub height: String,
    pub width: String,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum Request {
    Snapshot,
    Lookup {
        fullpath: String,
        #[serde(default)]
        owner: Option<String>,
    },
    Apply {
        revision: u64,
        records: Vec<Record>,
        cancel: bool,
    },
    Restore {
        revision: u64,
        records: Vec<Record>,
    },
    Remove {
        fullpath: String,
    },
    RemoveMany {
        revision: u64,
        paths: Vec<String>,
    },
    Clear,
    TemporarySet {
        owner: String,
        record: Record,
    },
    TemporaryRemove {
        owner: String,
        fullpath: String,
    },
}

#[derive(Clone, Default, Deserialize, Serialize)]
struct State {
    session: String,
    revision: u64,
    records: Vec<Record>,
    temporary: HashMap<String, (String, Record)>,
    // Replay results live for the UI session, including rejected mutations.
    operations: HashMap<String, (Value, Value)>,
}

// The lock covers each transition and its durable publication.
static STATE: OnceLock<Mutex<State>> = OnceLock::new();
static JOURNAL: OnceLock<PathBuf> = OnceLock::new();

/// Load or create the private journal before accepting any connections.
pub fn configure(path: &Path) -> Result<(), String> {
    if path.as_os_str().is_empty() {
        return Err("resolution journal path is empty".into());
    }
    let state = match std::fs::read(path) {
        Ok(bytes) => serde_json::from_slice::<State>(&bytes).map_err(|error| error.to_string())?,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
            let start = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map_err(|error| format!("cannot identify resolution session: {error}"))?
                .as_nanos();
            let state = State {
                session: format!("{}-{start}", std::process::id()),
                ..State::default()
            };
            persist(path, &state)?;
            state
        }
        Err(error) => return Err(error.to_string()),
    };
    if state.session.is_empty() {
        return Err("resolution journal has no session identity".into());
    }
    JOURNAL
        .set(path.to_path_buf())
        .map_err(|_| "resolution journal already configured")?;
    STATE
        .set(Mutex::new(state))
        .map_err(|_| "resolution state already configured")?;
    Ok(())
}

fn persist(path: &Path, state: &State) -> Result<(), String> {
    let bytes = serde_json::to_vec(state).map_err(|error| error.to_string())?;
    crate::files::file_service::persist_bytes(path, &bytes).map_err(|error| error.to_string())
}

/// Hold the state lock through queue publication so the verified permanent
/// snapshot cannot change between validation and the atomic file replacement.
pub(crate) fn with_permanent<T>(
    session: &str,
    revision: u64,
    operation: impl FnOnce(&[Record]) -> Result<T, String>,
) -> Result<T, String> {
    let state = STATE
        .get()
        .ok_or("resolution state is not configured")?
        .lock()
        .map_err(|_| "resolution state is poisoned")?;
    if state.session != session || state.revision != revision {
        return Err("resolution state changed".into());
    }
    operation(&state.records)
}

pub fn execute(
    request: Request,
    session: Option<&str>,
    operation_id: Option<&str>,
) -> Result<Value, String> {
    let mutex = STATE.get().ok_or("resolution state is not configured")?;
    let mut state = match mutex.lock() {
        Ok(state) => state,
        Err(poisoned) => {
            // A failed transition is recovered from the last atomically published journal.
            let mut state = poisoned.into_inner();
            let path = JOURNAL
                .get()
                .ok_or("resolution journal is not configured")?;
            let bytes = std::fs::read(path).map_err(|error| error.to_string())?;
            *state = serde_json::from_slice(&bytes).map_err(|error| error.to_string())?;
            mutex.clear_poison();
            state
        }
    };
    let current_session = state.session.clone();
    let mutation = !matches!(request, Request::Snapshot | Request::Lookup { .. });
    if session.is_some_and(|value| value != current_session) {
        return Err("resolution session changed".into());
    }
    if mutation && session.is_none() {
        return Err("resolution session is required".into());
    }
    if !mutation {
        return apply(&mut state, request).map(|mut value| {
            value["session"] = json!(current_session);
            value
        });
    }
    let encoded = if mutation {
        let id = operation_id
            .filter(|id| !id.is_empty())
            .ok_or("resolution operation identity is required")?;
        let encoded = serde_json::to_value(&request).map_err(|error| error.to_string())?;
        if let Some((original, result)) = state.operations.get(id) {
            if original != &encoded {
                return Err("resolution operation identity was reused".into());
            }
            return Ok(result.clone());
        }
        Some((id.to_owned(), encoded))
    } else {
        None
    };
    let temporary = matches!(
        request,
        Request::TemporarySet { .. } | Request::TemporaryRemove { .. }
    );
    let previous = (!temporary).then(|| state.records.clone());
    let mut next = state.clone();
    let result = match apply(&mut next, request) {
        Ok(mut value) => {
            value["session"] = json!(current_session);
            value["applied"] = json!(true);
            if let Some(records) = previous {
                value["previous_records"] = json!(records);
            }
            value
        }
        Err(message) => json!({
            "session": current_session,
            "revision": state.revision,
            "applied": false,
            "message": message
        }),
    };
    if let Some((id, encoded)) = encoded {
        next.operations.insert(id, (encoded, result.clone()));
        persist(
            JOURNAL
                .get()
                .ok_or("resolution journal is not configured")?,
            &next,
        )?;
        *state = next;
    }
    Ok(result)
}

fn apply(state: &mut State, request: Request) -> Result<Value, String> {
    match request {
        Request::Snapshot => {
            let mut first_by_path = std::collections::BTreeMap::new();
            for record in &state.records {
                first_by_path.entry(&record.fullpath).or_insert(record);
            }
            return Ok(json!({"revision": state.revision, "records": state.records,
                             "first_by_path": first_by_path}));
        }
        Request::Lookup { fullpath, owner } => {
            return Ok(json!({
                "revision": state.revision,
                "record": owner.as_deref().and_then(|owner| state.temporary.values()
                    .find(|(current, record)| current == owner && record.fullpath == fullpath)
                    .map(|(_, record)| record))
                    .or_else(|| state.records.iter().find(|record| record.fullpath == fullpath))
            }));
        }
        Request::TemporarySet { owner, record } => {
            if owner.is_empty()
                || record.fullpath.is_empty()
                || state
                    .records
                    .iter()
                    .any(|entry| entry.fullpath == record.fullpath)
                || state
                    .temporary
                    .values()
                    .any(|(current, _)| current == &owner)
            {
                return Err("resolution already exists or temporary owner is invalid".into());
            }
            state
                .temporary
                .insert(format!("owner:{owner}"), (owner, record));
        }
        Request::TemporaryRemove { owner, fullpath } => {
            if owner.is_empty() || fullpath.is_empty() {
                return Err("temporary resolution owner is invalid".into());
            }
            let key = state
                .temporary
                .iter()
                .find(|(_, (current, record))| current == &owner && record.fullpath == fullpath)
                .map(|(key, _)| key.clone());
            if let Some(key) = key {
                state.temporary.remove(&key);
            } else {
                let already_removed = state.operations.values().any(|(operation, result)| {
                    result.get("applied").and_then(Value::as_bool) == Some(true)
                        && operation.get("action").and_then(Value::as_str)
                            == Some("temporary_remove")
                        && operation.get("owner").and_then(Value::as_str) == Some(owner.as_str())
                        && operation.get("fullpath").and_then(Value::as_str)
                            == Some(fullpath.as_str())
                });
                if !already_removed {
                    return Err("temporary resolution owner mismatch".into());
                }
            }
        }
        Request::Apply {
            revision,
            records,
            cancel,
        } => {
            if revision != state.revision {
                return Err("resolution state changed".into());
            }
            let next = state
                .revision
                .checked_add(1)
                .ok_or("resolution revision overflow")?;
            let paths: std::collections::HashSet<&str> = records
                .iter()
                .map(|record| record.fullpath.as_str())
                .collect();
            state
                .records
                .retain(|record| !paths.contains(record.fullpath.as_str()));
            if !cancel {
                let mut positions = std::collections::HashMap::new();
                let mut replacements: Vec<Record> = Vec::new();
                for record in records {
                    if let Some(&index) = positions.get(&record.fullpath) {
                        replacements[index] = record;
                    } else {
                        positions.insert(record.fullpath.clone(), replacements.len());
                        replacements.push(record);
                    }
                }
                state.records.extend(replacements);
            }
            state.revision = next;
        }
        Request::Restore { revision, records } => {
            if revision != state.revision {
                return Err("resolution state changed".into());
            }
            let next = state
                .revision
                .checked_add(1)
                .ok_or("resolution revision overflow")?;
            state.records = records;
            state.revision = next;
        }
        Request::Remove { fullpath } => {
            let next = state
                .revision
                .checked_add(1)
                .ok_or("resolution revision overflow")?;
            state.records.retain(|record| record.fullpath != fullpath);
            state.revision = next;
        }
        Request::RemoveMany { revision, paths } => {
            if revision != state.revision {
                return Err("resolution state changed".into());
            }
            let next = state
                .revision
                .checked_add(1)
                .ok_or("resolution revision overflow")?;
            let paths: std::collections::HashSet<&str> = paths.iter().map(String::as_str).collect();
            state
                .records
                .retain(|record| !paths.contains(record.fullpath.as_str()));
            state.revision = next;
        }
        Request::Clear => {
            let next = state
                .revision
                .checked_add(1)
                .ok_or("resolution revision overflow")?;
            state.records.clear();
            state.revision = next;
        }
    }
    Ok(json!({"revision": state.revision}))
}
