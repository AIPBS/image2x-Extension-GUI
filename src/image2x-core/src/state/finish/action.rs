//! Deferred desktop power actions requested after a completed queue.

use std::collections::HashMap;
use std::io::Write;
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
    TransactionCountdown {
        action: u8,
        job_id: String,
    },
    TransactionComplete {
        job_id: String,
        commit_token: String,
        queue: Option<FinishQueue>,
        #[serde(default)]
        file_scan_active: bool,
        #[serde(default)]
        queue_restore_pending: bool,
        #[serde(default)]
        queue_removal_pending: bool,
    },
    TransactionAdvance {
        action: u8,
        job_id: String,
    },
    TransactionCancel {
        job_id: String,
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
    token: crate::ipc::cancel::frames::Cancellation,
    created: Instant,
}

static RESERVATIONS: OnceLock<Mutex<HashMap<String, Reservation>>> = OnceLock::new();
static POWER_GATE: Mutex<()> = Mutex::new(());

fn reservations() -> Result<std::sync::MutexGuard<'static, HashMap<String, Reservation>>, String> {
    RESERVATIONS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "finish reservation lock poisoned".into())
}

#[derive(Debug, Deserialize)]
pub struct FinishQueue {
    pub(crate) path: String,
    pub(crate) tables: Vec<Vec<crate::state::queue::SavedRow>>,
    pub(crate) session: String,
    pub(crate) revision: u64,
}

pub fn execute(
    id: &str,
    request: FinishAction,
    application_directory: &Path,
) -> Result<Value, String> {
    execute_with_connection(id, request, application_directory, None)
}

pub(crate) fn execute_with_connection(
    id: &str,
    request: FinishAction,
    application_directory: &Path,
    disconnected: Option<&std::sync::atomic::AtomicBool>,
) -> Result<Value, String> {
    let connection_gone =
        || disconnected.is_some_and(|flag| flag.load(std::sync::atomic::Ordering::Acquire));
    if connection_gone() {
        return Err("finish request disconnected".into());
    }
    let (action, countdown, marker, queue, reserved) = match request {
        FinishAction::TransactionCountdown { action, job_id } => {
            return crate::state::finish::transaction::countdown(
                &job_id,
                action,
                application_directory,
            );
        }
        FinishAction::TransactionComplete {
            job_id,
            commit_token,
            queue,
            file_scan_active,
            queue_restore_pending,
            queue_removal_pending,
        } => {
            return crate::state::finish::transaction::complete(
                &job_id,
                &commit_token,
                queue,
                application_directory,
                file_scan_active || queue_restore_pending || queue_removal_pending,
            );
        }
        FinishAction::TransactionCancel { job_id } => {
            return crate::state::finish::transaction::cancel(&job_id);
        }
        FinishAction::TransactionAdvance { action, job_id } => {
            return crate::state::finish::transaction::advance(
                &job_id,
                action,
                application_directory,
            )
            .map_err(|error| match error {
                crate::state::finish::transaction::AdvanceError::Countdown(message) => {
                    format!("Unable to schedule finish action: {message}")
                }
                crate::state::finish::transaction::AdvanceError::Perform(message) => {
                    format!("Unable to perform finish action: {message}")
                }
            });
        }
        FinishAction::Reserve { target_id } => {
            if target_id.is_empty() || target_id.len() > 128 {
                return Err("invalid finish reservation".into());
            }
            let mut entries = reservations()?;
            entries.retain(|_, value| value.created.elapsed() < Duration::from_secs(120));
            if entries.len() >= 32 {
                return Err("too many finish reservations".into());
            }
            let token = crate::ipc::cancel::frames::Cancellation::register(&target_id)?;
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
            if Path::new(&marker) != application_directory.join("AutoShutDown_W2xEX")
                || Path::new(&queue)
                    != application_directory.join("FilesList_W2xEX/FilesList_W2xEX_AutoSave.ini")
            {
                return Err("invalid recovery paths".into());
            }
            return super::recovery::inspect(Path::new(&marker), Path::new(&queue));
        }
    };
    if !(1..=4).contains(&action) {
        return Err("unknown finish action".into());
    }
    if countdown {
        let cancellation = crate::ipc::cancel::frames::Cancellation::register(id)?;
        if connection_gone() {
            return Err("finish request disconnected".into());
        }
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
        crate::ipc::cancel::frames::Cancellation::register(id)?
    };
    if cancellation.is_cancelled() || connection_gone() {
        return Err("finish action cancelled".into());
    }
    let guard = crate::state::finish::legacy::register(id)?;
    if connection_gone() {
        return Err("finish request disconnected".into());
    }
    perform(
        action,
        marker,
        queue,
        application_directory,
        &cancellation,
        Some(guard.cleanup()),
        Some(guard.dispatch()),
    )
}

/// Save the queue and marker before invoking a supervised power operation.
pub(crate) fn perform(
    action: u8,
    marker: Option<String>,
    queue: Option<FinishQueue>,
    application_directory: &Path,
    cancellation: &crate::ipc::cancel::frames::Cancellation,
    cleanup_confirmed: Option<&std::sync::atomic::AtomicBool>,
    dispatch_state: Option<&std::sync::atomic::AtomicBool>,
) -> Result<Value, String> {
    if cancellation.is_cancelled() {
        return Err("finish action cancelled".into());
    }
    // Serialize the save, marker, and supervised child as one power action.
    // Cancellation uses its own flag and never needs this lock.
    let _power = POWER_GATE.try_lock().map_err(|error| match error {
        std::sync::TryLockError::WouldBlock => "another finish action is active",
        std::sync::TryLockError::Poisoned(_) => "finish action lock poisoned",
    })?;
    if crate::state::finish::guard::cleanup_is_unconfirmed() {
        return Err("previous finish child cleanup was not confirmed".into());
    }
    crate::state::finish::gate::check_ready()
        .map_err(|error| format!("finish action gate unavailable: {error}"))?;
    if (action == 1 || action == 4) && (marker.is_none() || queue.is_none()) {
        return Err("shutdown or restart requires a queue snapshot and marker".into());
    }
    if marker.as_deref().is_some_and(|path| {
        Path::new(path) != application_directory.join("AutoShutDown_W2xEX")
            || (action != 1 && action != 4)
    }) {
        return Err("invalid shutdown marker".into());
    }
    match std::fs::symlink_metadata(application_directory.join("AutoShutDown_W2xEX")) {
        Ok(_) => {
            return Err(
                "shutdown marker already exists; previous recovery was not completed".into(),
            )
        }
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
        Err(error) => return Err(format!("unable to inspect shutdown marker: {error}")),
    }
    if let Some(queue) = queue {
        if marker.is_none() {
            return Err("queue snapshot requires shutdown or restart".into());
        }
        if Path::new(&queue.path)
            != application_directory.join("FilesList_W2xEX/FilesList_W2xEX_AutoSave.ini")
        {
            return Err("invalid shutdown queue path".into());
        }
        crate::state::settings::store::execute(
            &crate::state::settings::store::StorageRequest::SaveQueue {
                path: queue.path,
                tables: queue.tables,
                session: queue.session,
                revision: queue.revision,
            },
        )
        .map_err(|error| format!("unable to save file list; power action cancelled: {error}"))?;
    }
    if cancellation.is_cancelled() {
        return Err("finish action cancelled".into());
    }
    if let Some(path) = marker.as_deref() {
        let boot = crate::state::boot::current()
            .map_err(|error| format!("unable to identify current boot: {error}"))?;
        let marker = format!("image2x-shutdown-v1\n{boot}");
        let mut options = std::fs::OpenOptions::new();
        options.write(true).create_new(true);
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
        let mut file = options
            .open(path)
            .map_err(|error| format!("unable to create shutdown marker: {error}"))?;
        if let Err(error) = file
            .write_all(marker.as_bytes())
            .and_then(|()| file.sync_all())
        {
            drop(file);
            return match std::fs::remove_file(path) {
                Ok(()) => Err(format!("unable to write shutdown marker: {error}")),
                Err(cleanup) => Err(format!(
                    "unable to write shutdown marker: {error}; cleanup failed: {cleanup}"
                )),
            };
        }
    }
    let local = std::sync::atomic::AtomicBool::new(true);
    let local_dispatch = std::sync::atomic::AtomicBool::new(false);
    let dispatch_may_have_started = dispatch_state.unwrap_or(&local_dispatch);
    let cleanup = cleanup_confirmed.unwrap_or(&local);
    let outcome = if cancellation.is_cancelled() {
        Err("finish action cancelled".into())
    } else {
        crate::state::finish::guard::run(
            action,
            application_directory,
            cancellation,
            cleanup,
            dispatch_may_have_started,
        )
    };
    if let (Err(message), Some(marker)) = (outcome.as_ref(), marker) {
        if !cleanup.load(std::sync::atomic::Ordering::Acquire)
            || dispatch_may_have_started.load(std::sync::atomic::Ordering::Acquire)
        {
            return Err(format!(
                "{message}; shutdown marker retained because the power request may have been accepted"
            ));
        }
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

pub(crate) fn power_command(
    action: u8,
    _application_directory: &Path,
) -> Result<(std::path::PathBuf, Vec<String>), String> {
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
    Ok((program, args))
}
