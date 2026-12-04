//! Durable at-most-once receipts for destructive filesystem requests.
use std::fs::{self, OpenOptions};
use std::io::{self, BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::sync::Mutex;

use crate::{file_movement, file_service};
use serde_json::{json, Value};

// Serializes receipt creation and publication within this backend process.
static LOCK: Mutex<()> = Mutex::new(());
const PREFIX: &str = ".image2x-operation-";

pub(crate) fn file_operation(
    id: Option<&str>,
    operation: &file_service::FileOperation,
) -> io::Result<Value> {
    match operation {
        file_service::FileOperation::TrashOriginal { path, output } => {
            let identity = valid_id(id)?;
            let parent = std::path::absolute(path)?
                .parent()
                .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid source path"))?
                .to_path_buf();
            let recovery = parent.join(format!(".image2x-recovery-{identity}"));
            execute(id, path, serde_json::to_value(operation)?, Some(&recovery), || {
                crate::file_delete::validate(Path::new(path), Path::new(output))?;
                fs::hard_link(path, &recovery)?;
                fs::File::open(&recovery)?.sync_all()?;
                fs::File::open(&parent)?.sync_all()?;
                file_service::execute(&file_service::FileOperation::Trash { path: path.clone() })
                    .map_err(|error| io::Error::other(format!(
                        "{error}; recovery retained at {}", recovery.display()
                    )))
            })
        }
        file_service::FileOperation::Trash { path } => {
            let identity = valid_id(id)?;
            let parent = std::path::absolute(path)?
                .parent()
                .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid source path"))?
                .to_path_buf();
            let recovery = parent.join(format!(".image2x-recovery-{identity}"));
            execute(
                id,
                path,
                serde_json::to_value(operation)?,
                Some(&recovery),
                || {
                    if !fs::symlink_metadata(path)?.file_type().is_file() {
                        return Err(io::Error::new(
                            io::ErrorKind::InvalidInput,
                            "recycle requires a regular file",
                        ));
                    }
                    fs::hard_link(path, &recovery)?;
                    fs::File::open(&recovery)?.sync_all()?;
                    fs::File::open(&parent)?.sync_all()?;
                    file_service::execute(operation).map_err(|error| {
                        io::Error::other(format!(
                            "{error}; recovery retained at {}",
                            recovery.display()
                        ))
                    })
                },
            )
        }
        file_service::FileOperation::RemoveFile { path, output } => {
            let identity = valid_id(id)?;
            let parent = std::path::absolute(path)?
                .parent()
                .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid source path"))?
                .to_path_buf();
            let recovery = parent.join(format!(".image2x-recovery-{identity}"));
            execute(
                id,
                path,
                serde_json::to_value(operation)?,
                Some(&recovery),
                || {
                    crate::file_delete::remove(Path::new(path), Path::new(output), &recovery)?;
                    Ok(json!({}))
                },
            )
        }
        _ => file_service::execute(operation),
    }
}

pub(crate) fn movement(id: Option<&str>, operation: file_movement::Movement) -> io::Result<Value> {
    if let file_movement::Movement::ReplaceOriginal { original, .. } = &operation {
        let source = original.clone();
        let intent = serde_json::to_value(&operation)?;
        execute(id, &source, intent, None, || {
            file_movement::execute(operation)
        })
    } else {
        file_movement::execute(operation)
    }
}

pub(crate) fn animation(
    id: Option<&str>,
    request_id: &str,
    operation: crate::animation_flow::AnimationFlow,
    application: &Path,
) -> io::Result<Value> {
    if let crate::animation_flow::AnimationFlow::Finish {
        source,
        delete_original,
        replace_original,
        ..
    } = &operation
    {
        if *delete_original || *replace_original {
            let identity = valid_id(id)?;
            let source = source.clone();
            let parent = std::path::absolute(&source)?
                .parent()
                .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid source path"))?
                .to_path_buf();
            let recovery = parent.join(format!(".image2x-recovery-{identity}"));
            let intent = serde_json::to_value(&operation)?;
            return execute(id, &source, intent, Some(&recovery), || {
                if !fs::symlink_metadata(&source)?.file_type().is_file() {
                    return Err(io::Error::new(
                        io::ErrorKind::InvalidInput,
                        "animation source is not a regular file",
                    ));
                }
                fs::hard_link(&source, &recovery)?;
                fs::File::open(&recovery)?.sync_all()?;
                fs::File::open(&parent)?.sync_all()?;
                crate::animation_flow::run(request_id, operation, application).map_err(|error| {
                    io::Error::other(format!(
                        "{error}; recovery retained at {}",
                        recovery.display()
                    ))
                })
            });
        }
    }
    crate::animation_flow::run(request_id, operation, application).map_err(io::Error::other)
}

fn receipt(path: &Path, expected: &Value) -> io::Result<Option<io::Result<Value>>> {
    let file = match fs::File::open(path) {
        Ok(file) => file,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error),
    };
    let mut lines = BufReader::new(file).lines();
    let intent: Value = serde_json::from_str(
        &lines
            .next()
            .ok_or_else(|| io::Error::other("operation intent is incomplete"))??,
    )?;
    if intent != *expected {
        return Err(io::Error::other(
            "operation identity does not match its intent",
        ));
    }
    let Some(outcome) = lines.next() else {
        return Err(io::Error::other(format!(
            "operation outcome is unknown; receipt retained at {}",
            path.display()
        )));
    };
    let outcome = outcome?;
    let outcome = match lines.next() {
        Some(final_outcome) => final_outcome?,
        None => outcome,
    };
    let outcome: Value = serde_json::from_str(&outcome)
        .map_err(|_| io::Error::other("operation outcome is incomplete"))?;
    match outcome["ok"].as_bool() {
        Some(true) => Ok(Some(Ok(outcome["data"].clone()))),
        Some(false) => Ok(Some(Err(io::Error::other(
            outcome["error"].as_str().unwrap_or("operation failed"),
        )))),
        None => Err(io::Error::other("invalid operation outcome")),
    }
}

fn valid_id(id: Option<&str>) -> io::Result<&str> {
    id.filter(|id| {
        !id.is_empty()
            && id.len() <= 64
            && id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
    })
    .ok_or_else(|| {
        io::Error::new(
            io::ErrorKind::InvalidInput,
            "destructive operation identity is required",
        )
    })
}

fn execute(
    id: Option<&str>,
    source: &str,
    intent: Value,
    recovery: Option<&Path>,
