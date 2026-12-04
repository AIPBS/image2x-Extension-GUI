//! Startup decisions for settings creation and version migration.

use std::io;

use serde::Deserialize;
use serde_json::{json, Value};

use crate::settings_store::{self, StorageRequest};

#[derive(Debug, Deserialize)]
pub struct SettingsPolicy {
    path: String,
    legacy_path: String,
    backup_path: String,
    expected_version: String,
    beta: bool,
}

pub fn load(request: SettingsPolicy) -> io::Result<Value> {
    let metadata = settings_store::execute(&StorageRequest::LoadManagedSettings {
        path: request.path,
        legacy_path: request.legacy_path,
        backup_path: request.backup_path,
        expected_version: request.expected_version,
    })?;
    let first_run = metadata["exists"] == false;
    let upgrade = metadata["upgrade"] == true;
    Ok(json!({
        "initialize": first_run || upgrade,
        "recycle_defaults": first_run,
        "beta_channel_default": request.beta && (first_run || upgrade),
        "backup_exists": metadata["backup_exists"],
        "values": metadata["values"]
    }))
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
