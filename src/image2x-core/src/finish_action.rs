//! Deferred desktop power actions requested after a completed queue.

use std::collections::HashMap;
use std::path::Path;
use std::sync::{Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Debug, Deserialize)]
#[serde(tag = "operation", rename_all = "snake_case")]
pub enum FinishAction {
    Reserve {
        target_id: String,
    },
    Release {
        target_id: String,
    },
    Countdown {
        action: u8,
    },
    Execute {
        action: u8,
        marker: Option<String>,
        queue: Option<FinishQueue>,
        #[serde(default)]
        reserved: bool,
    },
    Recover {
        marker: String,
        queue: String,
    },
}

struct Reservation {
    token: crate::frame_cancel::Cancellation,
    created: Instant,
}

static RESERVATIONS: OnceLock<Mutex<HashMap<String, Reservation>>> = OnceLock::new();

fn reservations() -> Result<std::sync::MutexGuard<'static, HashMap<String, Reservation>>, String> {
    RESERVATIONS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "finish reservation lock poisoned".into())
}

#[derive(Debug, Deserialize)]
pub struct FinishQueue {
    path: String,
    tables: Vec<Vec<crate::queue::SavedRow>>,
    resolutions: Vec<crate::settings_store::QueueResolution>,
}

pub fn execute(
    id: &str,
    request: FinishAction,
    application_directory: &Path,
) -> Result<Value, String> {
    let (action, countdown, marker, queue, reserved) = match request {
        FinishAction::Reserve { target_id } => {
            if target_id.is_empty() || target_id.len() > 128 {
                return Err("invalid finish reservation".into());
            }
            let mut entries = reservations()?;
            entries.retain(|_, value| value.created.elapsed() < Duration::from_secs(120));
            if entries.len() >= 32 {
                return Err("too many finish reservations".into());
            }
            let token = crate::frame_cancel::Cancellation::register(&target_id)?;
            entries.insert(
                target_id,
                Reservation {
                    token,
                    created: Instant::now(),
                },
            );
            return Ok(json!({}));
        }
        FinishAction::Release { target_id } => {
            reservations()?.remove(&target_id);
            return Ok(json!({}));
        }
        FinishAction::Countdown { action } => (action, true, None, None, false),
        FinishAction::Execute {
            action,
            marker,
            queue,
            reserved,
        } => (action, false, marker, queue, reserved),
        FinishAction::Recover { marker, queue } => {
            if marker.is_empty() || queue.is_empty() {
                return Err("empty recovery path".into());
            }
            let bytes = match std::fs::read(&marker) {
                Ok(bytes) => Some(bytes),
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
                Err(error) => return Err(error.to_string()),
            };
            let (notify, uncertain) = if let Some(bytes) = bytes {
                let queue_exists = Path::new(&queue)
                    .try_exists()
                    .map_err(|error| error.to_string())?;
                let prefix = b"image2x-shutdown-v1\n";
                if let Some(saved) = bytes.strip_prefix(prefix) {
                    let saved = std::str::from_utf8(saved).map_err(|error| error.to_string())?;
                    let current =
                        crate::boot_identity::current().map_err(|error| error.to_string())?;
                    (saved != current && queue_exists, false)
                } else {
                    (false, queue_exists)
                }
            } else {
                (false, false)
            };
            match std::fs::remove_file(marker) {
                Ok(()) => {}
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
                Err(error) => return Err(error.to_string()),
            }
            return Ok(json!({"notify": notify, "uncertain": uncertain}));
        }
    };
    if !(1..=4).contains(&action) {
        return Err("unknown finish action".into());
    }
    if countdown {
        let cancellation = crate::frame_cancel::Cancellation::register(id)?;
        // The request owns its reservation for the entire cancellable countdown.
        let deadline = Instant::now() + Duration::from_secs(60);
        while Instant::now() < deadline {
            if cancellation.is_cancelled() {
                return Err("finish action cancelled".into());
            }
            thread::sleep(
                Duration::from_millis(100).min(deadline.saturating_duration_since(Instant::now())),
            );
        }
        return Ok(json!({"action": action, "save_queue": action == 1 || action == 4}));
    }
    // Power requests consume a pre-registered token; cancellation cannot race registration.
    let cancellation = if marker.is_some() || reserved {
        reservations()?
            .remove(id)
            .ok_or("missing finish reservation")?
            .token
    } else {
        crate::frame_cancel::Cancellation::register(id)?
    };
    if cancellation.is_cancelled() {
        return Err("finish action cancelled".into());
    }
    if (action == 1 || action == 4) && (marker.is_none() || queue.is_none()) {
        return Err("shutdown or restart requires a queue snapshot and marker".into());
    }
    if marker
        .as_deref()
        .is_some_and(|path| path.is_empty() || (action != 1 && action != 4))
    {
        return Err("invalid shutdown marker".into());
    }
    if let Some(queue) = queue {
        if marker.is_none() {
            return Err("queue snapshot requires shutdown or restart".into());
        }
        crate::settings_store::execute(&crate::settings_store::StorageRequest::SaveQueue {
            path: queue.path,
            tables: queue.tables,
            resolutions: Some(queue.resolutions),
        })
        .map_err(|error| format!("unable to save file list; power action cancelled: {error}"))?;
    }
    if cancellation.is_cancelled() {
        return Err("finish action cancelled".into());
    }
    if let Some(path) = marker.as_deref() {
        let boot = crate::boot_identity::current()
            .map_err(|error| format!("unable to identify current boot: {error}"))?;
        let marker = format!("image2x-shutdown-v1\n{boot}");
        crate::file_service::persist_bytes(Path::new(path), marker.as_bytes())
            .map_err(|error| format!("unable to write shutdown marker: {error}"))?;
    }
    let outcome = if cancellation.is_cancelled() {
        Err("finish action cancelled".into())
    } else {
        run_action(action, application_directory, &cancellation)
    };
    if let (Err(message), Some(marker)) = (outcome.as_ref(), marker) {
        if let Err(error) = std::fs::remove_file(marker) {
            if error.kind() != std::io::ErrorKind::NotFound {
                return Err(format!(
                    "{message}; unable to remove shutdown marker: {error}"
                ));
            }
        }
    }
    outcome
}

fn run_action(
    action: u8,
    application_directory: &Path,
    cancellation: &crate::frame_cancel::Cancellation,
) -> Result<Value, String> {
    #[cfg(windows)]
    let (program, args) = match action {
        1 | 4 => {
            let root = std::env::var_os("SystemRoot").ok_or("SystemRoot is not set")?;
            (
                Path::new(&root).join("System32").join("shutdown.exe"),
                vec![
                    if action == 1 { "/s" } else { "/r" }.to_owned(),
                    "/f".into(),
                    "/t".into(),
                    "0".into(),
                ],
            )
        }
        _ => (
            application_directory.join("nircmd-x64").join("nircmd.exe"),
            vec![if action == 2 { "standby" } else { "hibernate" }.to_owned()],
        ),
    };
    #[cfg(target_os = "macos")]
    let (program, args) = (
        Path::new("/usr/bin/osascript").to_path_buf(),
        vec![
            "-e".to_owned(),
            match action {
                1 => "tell application \"System Events\" to shut down",
                2 => "tell application \"System Events\" to sleep",
                4 => "tell application \"System Events\" to restart",
                3 => return Err("hibernate is not supported on macOS".into()),
                _ => return Err("unknown finish action".into()),
            }
            .to_owned(),
        ],
    );
    #[cfg(all(not(windows), not(target_os = "macos")))]
    let (program, args) = (
        Path::new("systemctl").to_path_buf(),
        vec![match action {
            1 => "poweroff",
            2 => "suspend",
            3 => "hibernate",
            4 => "reboot",
            _ => return Err("unknown finish action".into()),
        }
        .to_owned()],
    );
    // The supervisor owns the child and drains its pipes until exit or timeout.
    let result = crate::frame_process::run(
        &program,
        &args,
        application_directory,
        Instant::now() + Duration::from_secs(30),
        cancellation,
    );
    if !result.started
        || !result.finished
        || result.exit_code != Some(0)
        || !result.diagnostic.is_empty()
    {
        return Err(format!(
            "finish action failed: {} {}",
            result.diagnostic, result.stderr
        ));
    }
    Ok(json!({}))
}
