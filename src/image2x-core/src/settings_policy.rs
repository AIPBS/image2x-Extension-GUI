//! Startup decisions for settings creation and version migration.

use std::io;
use std::path::Path;
use std::sync::Mutex;

use serde::Deserialize;
use serde_json::{json, Value};

use crate::qt_ini::{IniMap, IniValue};
use crate::settings_store::{self, StorageRequest};

#[derive(Debug, Deserialize)]
pub struct SettingsPolicy {
    path: String,
    legacy_path: String,
    backup_path: Option<String>,
    expected_version: String,
    beta: bool,
}

pub fn load(request: SettingsPolicy) -> io::Result<Value> {
    let backup_path = match request.backup_path {
        Some(path) => path,
        None => backup_path(&request.path)?,
    };
    let metadata = settings_store::execute(&StorageRequest::LoadManagedSettings {
        path: request.path,
        legacy_path: request.legacy_path,
        backup_path,
        expected_version: request.expected_version,
    })?;
    let first_run = metadata["exists"] == false;
    let upgrade = metadata["upgrade"] == true;
    Ok(json!({
        "initialize": first_run || upgrade,
        "defaults_complete": first_run,
        "recycle_defaults": first_run,
        "beta_channel_default": request.beta && (first_run || upgrade),
        "initial_values": {
            "recycle": if first_run { Some(true) } else { None },
            "update_channel": if request.beta && (first_run || upgrade) { Some(1) } else { None }
        },
        "backup_exists": metadata["backup_exists"],
        "values": metadata["values"]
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
        settings_store::execute(&StorageRequest::RemoveBackup {
            path: backup_path(path)?,
        })?;
    }
    Ok(json!({}))
}

// Serializes save/reset requests until their atomic file replacement completes.
static SETTINGS_WRITE: Mutex<()> = Mutex::new(());

pub fn save(
    path: String,
    mut values: IniMap,
    migration_complete: Option<bool>,
) -> io::Result<Value> {
    let _guard = SETTINGS_WRITE
        .lock()
        .map_err(|_| io::Error::other("settings lock poisoned"))?;
    let migration_complete = match migration_complete {
        Some(value) => value,
        None => match std::fs::read(&path) {
            Ok(bytes) => matches!(
                crate::qt_ini::parse(&bytes, true)?.get("settings/__image2x_migration_complete"),
                Some(IniValue::String(value)) if value == "true"
            ),
            Err(error) if error.kind() == io::ErrorKind::NotFound => false,
            Err(error) => return Err(error),
        },
    };
    values.insert(
        "settings/__image2x_migration_complete".to_owned(),
        IniValue::String(migration_complete.to_string()),
    );
    values.insert(
        "/Warning/.".to_owned(),
        IniValue::String("Do not modify this file! It may cause the program to crash! If problems occur after the modification, delete this file and restart the program.".to_owned()),
    );
    settings_store::execute(&StorageRequest::SaveIni {
        path,
        values,
        utf8: true,
    })
}

pub fn reset(path: String) -> io::Result<Value> {
    let _guard = SETTINGS_WRITE
        .lock()
        .map_err(|_| io::Error::other("settings lock poisoned"))?;
    let mut values = IniMap::new();
    values.insert(
        "settings/__image2x_reset".to_owned(),
        IniValue::String("true".to_owned()),
    );
    settings_store::execute(&StorageRequest::SaveIni {
        path,
        values,
        utf8: true,
    })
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
