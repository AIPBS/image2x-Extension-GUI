//! Durable at-most-once receipts for destructive filesystem requests.
use std::fs::{self, OpenOptions};
use std::io::{self, BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::sync::Mutex;

use crate::files::{operation::movement, service};
use serde_json::{json, Value};

// Serializes receipt creation and publication within this backend process.
static LOCK: Mutex<()> = Mutex::new(());
const PREFIX: &str = ".image2x-operation-";
mod image;
mod video;

pub(crate) fn video(
    id: &str,
    operation: movement::Movement,
    snapshot: &Path,
    workspace: &Path,
    deadline: std::time::Instant,
) -> io::Result<Value> {
    video::finish(id, operation, snapshot, workspace, deadline)
}

pub(crate) fn file_operation(
    id: Option<&str>,
    operation: &service::FileOperation,
) -> io::Result<Value> {
    match operation {
        service::FileOperation::TrashOriginal { path, output } => {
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
                    crate::files::operation::delete::validate(Path::new(path), Path::new(output))?;
                    fs::hard_link(path, &recovery)?;
                    fs::File::open(&recovery)?.sync_all()?;
                    fs::File::open(&parent)?.sync_all()?;
                    service::execute(&service::FileOperation::Trash { path: path.clone() }).map_err(
                        |error| {
                            io::Error::other(format!(
                                "{error}; recovery retained at {}",
                                recovery.display()
                            ))
                        },
                    )
                },
            )
        }
        service::FileOperation::Trash { path } => {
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
                    service::execute(operation).map_err(|error| {
                        io::Error::other(format!(
                            "{error}; recovery retained at {}",
                            recovery.display()
                        ))
                    })
                },
            )
        }
        service::FileOperation::RemoveFile { path, output } => {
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
                    crate::files::operation::delete::remove(
                        Path::new(path),
                        Path::new(output),
                        &recovery,
                    )?;
                    Ok(json!({}))
                },
            )
        }
        _ => service::execute(operation),
    }
}

pub(crate) fn movement(id: Option<&str>, operation: movement::Movement) -> io::Result<Value> {
    if matches!(&operation, movement::Movement::FinishImage { .. }) {
        return image::finish(id, operation);
    }
    if let movement::Movement::ReplaceOriginal { original, .. } = &operation {
        let source = original.clone();
        let intent = serde_json::to_value(&operation)?;
        execute(id, &source, intent, None, || movement::execute(operation))
    } else {
        movement::execute(operation)
    }
}

pub(crate) fn animation(
    id: Option<&str>,
    request_id: &str,
    operation: crate::media::animation::flow::AnimationFlow,
) -> io::Result<Value> {
    if let crate::media::animation::flow::AnimationFlow::Finish {
        source,
        delete_original,
        replace_original,
        trash_original,
        trash_replaced,
        ..
    } = &operation
    {
        // The one classification also decides whether this receipt is needed.
        if crate::media::animation::flow::disposal(
            *delete_original,
            *replace_original,
            *trash_original,
            *trash_replaced,
        )
        .destructive
        {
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
                crate::media::animation::flow::run(request_id, operation).map_err(|error| {
                    io::Error::other(format!(
                        "{error}; recovery retained at {}",
                        recovery.display()
                    ))
                })
            });
        }
    }
    crate::media::animation::flow::run(request_id, operation).map_err(io::Error::other)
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
    action: impl FnOnce() -> io::Result<Value>,
) -> io::Result<Value> {
    let id = valid_id(id)?;
    let source = std::path::absolute(source)?;
    let parent = source
        .parent()
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid source path"))?;
    let journal = parent.join(format!("{PREFIX}{id}"));
    let lock = parent.join(".image2x-operation-lock");
    let _guard = LOCK
        .lock()
        .map_err(|_| io::Error::other("operation receipt lock poisoned"))?;
    if let Some(result) = receipt(&journal, &intent)? {
        if let Err(lock_error) = recover_completed_lock(&lock, id) {
            return Err(match result {
                Err(error) => io::Error::other(format!("{error}; {lock_error}")),
                Ok(_) => lock_error,
            });
        }
        if let Ok(data) = &result {
            finish_cleanup(parent, recovery, data).map_err(|error| cleanup_error(error, data))?;
        }
        return result;
    }
    // A directory lock prevents two backend processes from starting destructive
    // operations there; a crash leaves it in place and is treated as uncertain.
    fs::create_dir(&lock).map_err(|error| {
        io::Error::other(format!(
            "operation lock unavailable at {}: {error}",
            lock.display()
        ))
    })?;
    let owner = lock.join("owner");
    let mut owner_file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&owner)
        .map_err(|error| {
            io::Error::other(format!(
                "operation lock retained at {}: {error}",
                lock.display()
            ))
        })?;
    writeln!(owner_file, "{id}\n{}", std::process::id())
        .and_then(|()| owner_file.sync_all())
        .map_err(|error| {
            io::Error::other(format!(
                "operation lock retained at {}: {error}",
                lock.display()
            ))
        })?;
    drop(owner_file);
    fs::File::open(&lock)
        .and_then(|file| file.sync_all())
        .and_then(|()| fs::File::open(parent)?.sync_all())
        .map_err(|error| {
            io::Error::other(format!(
                "operation lock retained at {}: {error}",
                lock.display()
            ))
        })?;
    let result = run_locked(&journal, &intent, recovery, action);
    if !matches!(receipt(&journal, &intent), Ok(Some(_))) {
        return Err(io::Error::other(format!(
            "operation outcome is unknown; lock retained at {}",
            lock.display()
        )));
    }
    if result.is_err()
        && (recovery.is_some_and(Path::exists)
            || result
                .as_ref()
                .err()
                .is_some_and(|error| error.to_string().contains("retained")))
    {
        return Err(io::Error::other(format!(
            "{}; operation lock retained at {}",
            result
                .err()
                .map_or_else(|| "operation failed".to_owned(), |error| error.to_string()),
            lock.display()
        )));
    }
    if let Err(error) = fs::remove_file(&owner).and_then(|()| fs::remove_dir(&lock)) {
        return Err(io::Error::other(format!(
            "operation lock retained at {}: {error}",
            lock.display()
        )));
    }
    result
}

fn recover_completed_lock(lock: &Path, id: &str) -> io::Result<()> {
    let owner = lock.join("owner");
    let text = match fs::read_to_string(&owner) {
        Ok(text) => text,
        Err(error) if error.kind() == io::ErrorKind::NotFound && !lock.exists() => return Ok(()),
        Err(error) => {
            return Err(io::Error::other(format!(
                "operation receipt exists; lock retained at {}: {error}",
                lock.display()
            )))
        }
    };
    let mut lines = text.lines();
    if lines.next() != Some(id) {
        return Ok(());
    }
    let pid: u32 = lines
        .next()
        .ok_or_else(|| io::Error::other("invalid operation lock owner"))?
        .parse()
        .map_err(|_| io::Error::other("invalid operation lock owner"))?;
    if Path::new("/proc").join(pid.to_string()).exists() {
        return Err(io::Error::other(format!(
            "operation completed; cleanup is still pending at {}",
            lock.display()
        )));
    }
    fs::remove_file(owner)
        .and_then(|()| fs::remove_dir(lock))
        .map_err(|error| {
            io::Error::other(format!(
                "operation completed; lock retained at {}: {error}",
                lock.display()
            ))
        })
}

fn run_locked(
    journal: &PathBuf,
    intent: &Value,
    recovery: Option<&Path>,
    action: impl FnOnce() -> io::Result<Value>,
) -> io::Result<Value> {
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(journal)?;
    writeln!(file, "{intent}")?;
    file.sync_all()?;
    fs::File::open(
        journal
            .parent()
            .ok_or_else(|| io::Error::other("missing receipt directory"))?,
    )?
    .sync_all()?;
    let result = action();
    let outcome = match &result {
        Ok(data) => json!({"ok":true,"data":data}),
        Err(error) => json!({"ok":false,"error":error.to_string()}),
    };
    if let Err(error) = writeln!(file, "{outcome}").and_then(|()| file.sync_all()) {
        return Err(io::Error::other(format!(
            "operation outcome is unknown; receipt retained at {}: {error}",
            journal.display()
        )));
    }
    if let Ok(data) = &result {
        let parent = journal
            .parent()
            .ok_or_else(|| io::Error::other("missing receipt directory"))?;
        if let Err(error) = finish_cleanup(parent, recovery, data) {
            let error = cleanup_error(error, data);
            let outcome = json!({"ok": false, "error": error.to_string()});
            writeln!(file, "{outcome}")
                .and_then(|()| file.sync_all())
                .map_err(|write_error| {
                    io::Error::other(format!(
                        "operation outcome is unknown; receipt retained at {}: {write_error}",
                        journal.display()
                    ))
                })?;
            return Err(error);
        }
    }
    result
}

fn cleanup_error(error: io::Error, data: &Value) -> io::Error {
    match data.get("output_path").and_then(Value::as_str) {
        Some(path) if !path.is_empty() => {
            io::Error::other(format!("{error}; completed output at {path}"))
        }
        _ => error,
    }
}

fn finish_cleanup(parent: &Path, recovery: Option<&Path>, data: &Value) -> io::Result<()> {
    if let Some(recovery) = recovery {
        match fs::remove_file(recovery) {
            Ok(()) => {}
            Err(error) if error.kind() == io::ErrorKind::NotFound => {}
            Err(error) => {
                return Err(io::Error::other(format!(
                    "completed deletion recovery retained at {}: {error}",
                    recovery.display()
                )))
            }
        }
    }
    if let Some(path) = data.get("recovery").and_then(Value::as_str) {
        let path = Path::new(path);
        if path.try_exists()? {
            let name = path
                .file_name()
                .and_then(|name| name.to_str())
                .unwrap_or("");
            let directory = path
                .parent()
                .ok_or_else(|| io::Error::other("invalid replacement recovery"))?;
            if !name.starts_with(".image2x-replace-")
                || fs::canonicalize(directory)? != fs::canonicalize(parent)?
            {
                return Err(io::Error::other("invalid replacement recovery path"));
            }
            crate::files::operation::replace::cleanup_copies(path)?;
        }
    }
    Ok(())
}
