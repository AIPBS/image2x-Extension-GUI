//! Persistent settings and queue file ownership, retaining Qt's INI encoding.

use std::fs;
use std::io;
use std::path::Path;

use serde::Deserialize;
use serde_json::{json, Value};

use crate::file_service::persist;
use crate::qt_ini::{self, IniMap, IniValue};

#[derive(Debug, Deserialize)]
#[serde(tag = "operation", rename_all = "snake_case")]
pub enum StorageRequest {
    LoadManagedSettings {
        path: String,
        legacy_path: String,
        backup_path: String,
        expected_version: String,
    },
    LoadSettings {
        path: String,
        legacy_path: String,
        backup_path: String,
    },
    PrepareSettings {
        path: String,
        backup_path: String,
        stored_version: String,
        expected_version: String,
    },
    RemoveBackup {
        path: String,
    },
    MergeSettings {
        current_keys: Vec<String>,
        previous_keys: Vec<String>,
    },
    LoadQueue {
        path: String,
    },
    SaveIni {
        path: String,
        values: IniMap,
        utf8: bool,
    },
    SaveQueue {
        path: String,
        tables: Vec<Vec<crate::queue::SavedRow>>,
        #[serde(default)]
        resolutions: Option<Vec<QueueResolution>>,
    },
}

#[derive(Debug, Deserialize)]
pub struct QueueResolution {
    pub path: String,
    pub height: String,
    pub width: String,
}

pub fn execute(request: &StorageRequest) -> io::Result<Value> {
    match request {
        StorageRequest::LoadManagedSettings {
            path,
            legacy_path,
            backup_path,
            expected_version,
        } => {
            let path = checked(path)?;
            let legacy = checked(legacy_path)?;
            let backup = checked(backup_path)?;
            if !path.exists() && path != legacy && legacy.is_file() {
                persist(path, legacy)?;
            }
            let mut values = match fs::read(path) {
                Ok(bytes) => qt_ini::parse(&bytes, true)?,
                Err(error) if error.kind() == io::ErrorKind::NotFound => {
                    return Ok(json!({"exists": false}));
                }
                Err(error) => return Err(error),
            };
            if text(&values, "settings/__image2x_reset") == "true" {
                return Ok(json!({"exists": false}));
            }
            let complete = text(&values, "settings/__image2x_migration_complete") == "true";
            let backup_exists = backup.is_file();
            let previous = if complete {
                None
            } else {
                match fs::read(backup) {
                    Ok(bytes) => Some(qt_ini::parse(&bytes, true)?),
                    Err(error) if error.kind() == io::ErrorKind::NotFound => None,
                    Err(error) => return Err(error),
                }
            };
            let upgrade = text(&values, "settings/VERSION") != *expected_version;
            if upgrade {
                if complete || previous.is_none() {
                    persist(backup, path)?;
                }
            } else if !complete {
                if let Some(previous) = &previous {
                    for (key, value) in previous {
                        if !matches!(value, IniValue::Invalid) {
                            values.insert(key.clone(), value.clone());
                        }
                    }
                }
            }
            Ok(
                json!({"exists": true, "upgrade": upgrade, "backup_exists": backup_exists || upgrade, "values": values}),
            )
        }
        StorageRequest::LoadSettings {
            path,
            legacy_path,
            backup_path,
        } => {
            let path = checked(path)?;
            let legacy = checked(legacy_path)?;
            if !path.exists() && path != legacy && legacy.is_file() {
                persist(path, legacy)?;
            }
            match fs::read(path) {
                Ok(bytes) => {
                    let values = qt_ini::parse(&bytes, true)?;
                    let backup = checked(backup_path)?;
                    let previous = if backup.is_file() {
                        Some(qt_ini::parse(&fs::read(backup)?, true)?)
                    } else {
                        None
                    };
                    Ok(
                        json!({"exists": true, "values": values, "backup_exists": previous.is_some(), "previous": previous}),
                    )
                }
                Err(error) if error.kind() == io::ErrorKind::NotFound => {
                    Ok(json!({"exists": false}))
                }
                Err(error) => Err(error),
            }
        }
        StorageRequest::PrepareSettings {
            path,
            backup_path,
            stored_version,
            expected_version,
        } => {
            let upgrade = stored_version != expected_version;
            let backup = checked(backup_path)?;
            let had_backup = backup.is_file();
            if upgrade && !had_backup {
                persist(backup, checked(path)?)?;
            }
            Ok(json!({"upgrade": upgrade, "had_backup": had_backup}))
        }
        StorageRequest::RemoveBackup { path } => {
            match fs::remove_file(checked(path)?) {
                Ok(()) => {}
                Err(error) if error.kind() == io::ErrorKind::NotFound => {}
                Err(error) => return Err(error),
            }
            Ok(json!({}))
        }
        StorageRequest::MergeSettings {
            current_keys,
            previous_keys,
        } => {
            let mut selected = std::collections::BTreeMap::new();
            for key in current_keys {
                selected.insert(key, "current");
            }
            for key in previous_keys {
                selected.insert(key, "previous");
            }
            Ok(json!({"selected": selected}))
        }
        StorageRequest::LoadQueue { path } => {
            let values = qt_ini::parse(&fs::read(checked(path)?)?, false)?;
            let mut tables = Vec::new();
            let mut count_total = 0usize;
            for section in ["table_image", "table_gif", "table_video"] {
                let key = format!("{section}/rowCount");
                let count = match values.get(&key) {
                    Some(IniValue::String(value)) => value.trim().parse::<u64>().map_err(|_| {
                        io::Error::new(
                            io::ErrorKind::InvalidData,
                            "invalid saved file-list row count",
                        )
                    })?,
                    _ => {
                        return Err(io::Error::new(
                            io::ErrorKind::InvalidData,
                            "missing saved file-list row count",
                        ))
                    }
                };
                if count > 1_000_000 {
                    return Err(io::Error::new(
                        io::ErrorKind::InvalidData,
                        "saved file list has too many rows",
                    ));
                }
                count_total += count as usize;
                if count_total > 1_000_000 {
                    return Err(io::Error::new(
                        io::ErrorKind::InvalidData,
                        "saved file list has too many rows",
                    ));
                }
                let mut rows = Vec::with_capacity(count as usize);
                for index in 0..count {
                    let prefix = format!("{section}/{index}_");
                    for field in ["FileName", "status", "fullPath"] {
                        if !matches!(
                            values.get(&format!("{prefix}{field}")),
                            Some(IniValue::String(_))
                        ) {
                            return Err(io::Error::new(
                                io::ErrorKind::InvalidData,
                                "invalid saved file-list row",
                            ));
                        }
                    }
                    if let Some(value) = values.get(&format!("{prefix}CustRes_str")) {
                        if !matches!(value, IniValue::String(_)) {
                            return Err(io::Error::new(
                                io::ErrorKind::InvalidData,
                                "invalid saved file-list resolution",
                            ));
                        }
                    }
                    rows.push(crate::queue::SavedRow {
                        name: text(&values, &format!("{prefix}FileName")),
                        status: text(&values, &format!("{prefix}status")),
                        path: text(&values, &format!("{prefix}fullPath")),
                        resolution: text(&values, &format!("{prefix}CustRes_str")),
                        height: text(&values, &format!("{prefix}CustRes_height")),
                        width: text(&values, &format!("{prefix}CustRes_width")),
                    });
                }
                tables.push(rows);
            }
            let rows = crate::queue::restore(tables)
                .map_err(|error| io::Error::new(io::ErrorKind::InvalidData, error))?;
            Ok(json!({"rows": rows}))
        }
        StorageRequest::SaveIni { path, values, utf8 } => {
            let bytes = qt_ini::write(values, *utf8)?;
            crate::file_service::persist_bytes(checked(path)?, &bytes)?;
            Ok(json!({}))
        }
        StorageRequest::SaveQueue {
            path,
            tables,
            resolutions,
        } => {
            if tables.len() != 3 || tables.iter().map(Vec::len).sum::<usize>() > 1_000_000 {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "invalid file list",
                ));
            }
            let mut values = IniMap::new();
            let mut dimensions = std::collections::HashMap::new();
            if let Some(resolutions) = resolutions {
                for resolution in resolutions {
                    dimensions.entry(&resolution.path).or_insert(resolution);
                }
            }
            values.insert("Warning/EN".to_owned(), IniValue::String(
                "Do not modify this file! It may cause the program to crash! If problems occur after the modification, delete this file and restart the program.".to_owned(),
            ));
            for (section, rows) in ["table_image", "table_gif", "table_video"]
                .into_iter()
                .zip(tables)
            {
                values.insert(
                    format!("{section}/rowCount"),
                    IniValue::String(rows.len().to_string()),
                );
                for (index, row) in rows.iter().enumerate() {
                    let prefix = format!("{section}/{index}_");
                    for (key, value) in [
                        ("FileName", &row.name),
                        ("status", &row.status),
                        ("fullPath", &row.path),
                        ("CustRes_str", &row.resolution),
                    ] {
                        values.insert(format!("{prefix}{key}"), IniValue::String(value.clone()));
                    }
                    if !row.resolution.is_empty() {
                        let matched = dimensions.get(&row.path);
                        let (height, width) = if resolutions.is_some() {
                            matched.map_or(("", ""), |value| {
                                (value.height.as_str(), value.width.as_str())
                            })
                        } else {
                            (row.height.as_str(), row.width.as_str())
                        };
                        values.insert(
                            format!("{prefix}CustRes_height"),
                            IniValue::String(height.to_owned()),
                        );
                        values.insert(
                            format!("{prefix}CustRes_width"),
                            IniValue::String(width.to_owned()),
                        );
                    }
                }
            }
            crate::file_service::persist_bytes(checked(path)?, &qt_ini::write(&values, false)?)?;
            Ok(json!({}))
        }
    }
}

fn text(values: &IniMap, key: &str) -> String {
    match values.get(key) {
        Some(IniValue::String(value)) => value.clone(),
        _ => String::new(),
    }
}

fn checked(path: &str) -> io::Result<&Path> {
    if path.is_empty() {
        Err(io::Error::new(io::ErrorKind::InvalidInput, "empty path"))
    } else {
        Ok(Path::new(path))
    }
}
