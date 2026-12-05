//! Startup decisions for settings creation and version migration.

use std::collections::{HashMap, HashSet};
use std::io;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

use crate::state::settings::document::{self, Values};
use crate::state::settings::qt_ini::{IniMap, IniValue};
use crate::state::settings::store::{self, StorageRequest};

/// The first run mirrors the recycle-bin default into the two menu actions that
/// track it; the update channel follows the build's beta flag.
const RECYCLE_REPLACE_KEY: &str =
    "settings/QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile";
const RECYCLE_DELETE_KEY: &str = "settings/QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal";
const UPDATE_CHANNEL_KEY: &str = "settings/comboBox_UpdateChannel";

#[derive(Debug, Deserialize)]
pub struct SettingsPolicy {
    path: String,
    legacy_path: String,
    backup_path: Option<String>,
    expected_version: String,
    beta: bool,
    /// Option counts by widget object name, reported by the UI so a bounded
    /// index can be held inside the list its widget offers.
    #[serde(default)]
    option_counts: HashMap<String, u32>,
}

pub fn load(request: SettingsPolicy) -> io::Result<Value> {
    let path = std::path::absolute(&request.path)?;
    let mut state = SETTINGS_WRITE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| io::Error::other("settings lock poisoned"))?;
    set_phase(&mut state, path.clone(), Phase::Loading)?;
    let backup_path = match request.backup_path {
        Some(path) => path,
        None => backup_path(&request.path)?,
    };
    let metadata = store::execute(&StorageRequest::LoadManagedSettings {
        path: request.path,
        legacy_path: request.legacy_path,
        backup_path,
        expected_version: request.expected_version,
    })?;
    let first_run = metadata["exists"] == false;
    let upgrade = metadata["upgrade"] == true;
    let mut values = match metadata.get("values") {
        Some(stored) => document::decode(&serde_json::from_value::<IniMap>(stored.clone())?),
        None => document::decode(&IniMap::new()),
    };
    document::clamp(&mut values, &request.option_counts);
    set_phase(
        &mut state,
        path,
        if first_run || upgrade {
            Phase::Defaults(first_run)
        } else {
            Phase::Applying
        },
    )?;
    let mut initial = Vec::new();
    if first_run {
        initial.push(json!({"key": RECYCLE_REPLACE_KEY, "value": "true"}));
        initial.push(json!({"key": RECYCLE_DELETE_KEY, "value": "true"}));
    }
    if request.beta && (first_run || upgrade) {
        initial.push(json!({"key": UPDATE_CHANNEL_KEY, "value": "1"}));
    }
    Ok(json!({
        "initialize": first_run || upgrade,
        "defaults_complete": first_run,
        "initial_values": initial,
        "backup_exists": metadata["backup_exists"],
        "values": values,
        "bindings": document::bindings()
    }))
}

fn backup_path(path: &str) -> io::Result<String> {
    if path.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "empty settings path",
        ));
    }
    Path::new(path)
        .with_file_name("settings_old.ini")
        .into_os_string()
        .into_string()
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "invalid settings path"))
}

pub fn finalize(path: &str, had_backup: bool) -> io::Result<Value> {
    if had_backup {
        store::execute(&StorageRequest::RemoveBackup {
            path: backup_path(path)?,
        })?;
    }
    Ok(json!({}))
}

// The lock covers save/reset publication and retains reset decisions for this backend lifetime.
#[derive(Clone, Default, Deserialize, Serialize)]
struct SessionState {
    reset_paths: HashSet<PathBuf>,
    phases: HashMap<PathBuf, Phase>,
}

#[derive(Clone, Deserialize, Serialize)]
enum Phase {
    Loading,
    Defaults(bool),
    Applying,
    Ready,
}

#[derive(Deserialize)]
#[serde(untagged)]
enum StoredState {
    Session(SessionState),
    Legacy(HashSet<PathBuf>),
}

static SETTINGS_WRITE: OnceLock<Mutex<SessionState>> = OnceLock::new();
static SETTINGS_JOURNAL: OnceLock<PathBuf> = OnceLock::new();

/// Load reset prohibitions for the lifetime of the owning UI session.
pub fn configure(path: &Path) -> io::Result<()> {
    if path.as_os_str().is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "empty settings session path",
        ));
    }
    let state = match std::fs::read(path) {
        Ok(bytes) => match serde_json::from_slice::<StoredState>(&bytes)? {
            StoredState::Session(state) => state,
            StoredState::Legacy(reset_paths) => SessionState {
                reset_paths,
                phases: HashMap::new(),
            },
        },
        Err(error) if error.kind() == io::ErrorKind::NotFound => SessionState::default(),
        Err(error) => return Err(error),
    };
    SETTINGS_WRITE
        .set(Mutex::new(state))
        .map_err(|_| io::Error::other("settings state already configured"))?;
    SETTINGS_JOURNAL
        .set(path.to_path_buf())
        .map_err(|_| io::Error::other("settings journal already configured"))?;
    Ok(())
}

fn persist_state(state: &SessionState) -> io::Result<()> {
    if let Some(path) = SETTINGS_JOURNAL.get() {
        let bytes = serde_json::to_vec(state)?;
        crate::files::service::persist_bytes(path, &bytes)?;
    }
    Ok(())
}

fn set_phase(state: &mut SessionState, path: PathBuf, phase: Phase) -> io::Result<()> {
    let mut next = state.clone();
    next.phases.insert(path, phase);
    persist_state(&next)?;
    *state = next;
    Ok(())
}

pub fn auto_save_allowed(path: &str) -> io::Result<Value> {
    if path.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "empty settings path",
        ));
    }
    let state = SETTINGS_WRITE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| io::Error::other("settings lock poisoned"))?;
    let path = std::path::absolute(path)?;
    if state.reset_paths.contains(&path) {
        return Ok(json!({"allowed": false}));
    }
    if !matches!(state.phases.get(&path), Some(Phase::Ready)) {
        return Err(io::Error::other("settings initialization did not complete"));
    }
    Ok(json!({"allowed": true}))
}

pub fn save(
    path: String,
    values: Values,
    migration_complete: Option<bool>,
    intent: &str,
) -> io::Result<Value> {
    let mut state = SETTINGS_WRITE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| io::Error::other("settings lock poisoned"))?;
    let absolute_path = std::path::absolute(&path)?;
    if state.reset_paths.contains(&absolute_path) {
        return Err(io::Error::other(
            "settings were reset; restart before saving",
        ));
    }
    match (state.phases.get(&absolute_path), intent) {
        (Some(Phase::Ready), "normal") | (Some(Phase::Applying), "apply") => {}
        (Some(Phase::Defaults(expected)), "defaults") if migration_complete == Some(*expected) => {}
        _ => return Err(io::Error::other("settings initialization did not complete")),
    }
    let existing = match std::fs::read(&path) {
        Ok(bytes) => crate::state::settings::qt_ini::parse(&bytes, true)?,
        Err(error) if error.kind() == io::ErrorKind::NotFound => IniMap::new(),
        Err(error) => return Err(error),
    };
    let migration_complete = match migration_complete {
        Some(value) => value,
        None => matches!(
            existing.get("settings/__image2x_migration_complete"),
            Some(IniValue::String(value)) if value == "true"
        ),
    };
    let mut values = document::encode(&values, &existing);
    values.insert(
        "settings/__image2x_migration_complete".to_owned(),
        IniValue::String(migration_complete.to_string()),
    );
    values.insert(
        "/Warning/.".to_owned(),
        IniValue::String("Do not modify this file! It may cause the program to crash! If problems occur after the modification, delete this file and restart the program.".to_owned()),
    );
    let result = store::execute(&StorageRequest::SaveIni {
        path,
        values,
        utf8: true,
    })?;
    if intent == "apply" {
        set_phase(&mut state, absolute_path, Phase::Ready)?;
    }
    Ok(result)
}

pub fn reset(path: String) -> io::Result<Value> {
    let mut state = SETTINGS_WRITE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| io::Error::other("settings lock poisoned"))?;
    let absolute_path = std::path::absolute(&path)?;
    let previous = state.clone();
    let mut next = previous.clone();
    next.reset_paths.insert(absolute_path);
    persist_state(&next)?;
    *state = next;
    let mut values = IniMap::new();
    values.insert(
        "settings/__image2x_reset".to_owned(),
        IniValue::String("true".to_owned()),
    );
    let result = store::execute(&StorageRequest::SaveIni {
        path,
        values,
        utf8: true,
    });
    match result {
        Ok(value) => Ok(value),
        Err(error) => {
            if let Err(rollback) = persist_state(&previous) {
                return Err(io::Error::other(format!(
                    "{error}; reset prohibition retained: {rollback}"
                )));
            }
            *state = previous;
            Err(error)
        }
    }
}

#[derive(Debug, Deserialize)]
pub struct GpuOption {
    enabled: String,
    tile: String,
}

pub fn gpu_option(options: &[GpuOption], index: i32) -> io::Result<Value> {
    if options.is_empty() {
        return Ok(json!({"selected": false}));
    }
    let option = usize::try_from(index)
        .ok()
        .and_then(|index| options.get(index))
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "invalid GPU selection"))?;
    let tile = option.tile.trim().parse::<i32>().unwrap_or(0);
    Ok(json!({"selected": true, "enabled": option.enabled == "true", "tile": tile}))
}
