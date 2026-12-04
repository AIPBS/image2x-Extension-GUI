//! Deferred desktop power actions requested after a completed queue.

use std::path::Path;
use std::thread;
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Debug, Deserialize)]
#[serde(tag = "operation", rename_all = "snake_case")]
pub enum FinishAction {
    Countdown { action: u8 },
    Execute { action: u8, marker: Option<String> },
    Recover { marker: String, queue: String },
}

pub fn execute(
    id: &str,
    request: FinishAction,
    application_directory: &Path,
) -> Result<Value, String> {
    let (action, countdown, marker) = match request {
        FinishAction::Countdown { action } => (action, true, None),
        FinishAction::Execute { action, marker } => (action, false, marker),
        FinishAction::Recover { marker, queue } => {
            if marker.is_empty() || queue.is_empty() {
                return Err("empty recovery path".into());
            }
            let notify = Path::new(&marker).exists() && Path::new(&queue).exists();
            match std::fs::remove_file(marker) {
                Ok(()) => {}
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
                Err(error) => return Err(error.to_string()),
            }
            return Ok(json!({"notify": notify}));
        }
    };
    if !(1..=4).contains(&action) {
        return Err("unknown finish action".into());
    }
    if countdown {
        // The request thread owns the delay; terminating the core cancels it.
        thread::sleep(Duration::from_secs(60));
        return Ok(json!({"action": action, "save_queue": action == 1 || action == 4}));
    }
    if let Some(path) = marker.as_deref() {
        if path.is_empty() || (action != 1 && action != 4) {
            return Err("invalid shutdown marker".into());
        }
        crate::file_service::persist_bytes(Path::new(path), b"Don't delete this file!!")
            .map_err(|error| format!("unable to write shutdown marker: {error}"))?;
    }
    let outcome = run_action(id, action, application_directory);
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

fn run_action(id: &str, action: u8, application_directory: &Path) -> Result<Value, String> {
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
    let cancellation = crate::frame_cancel::Cancellation::register(id)?;
    let result = crate::frame_process::run(
        &program,
        &args,
        application_directory,
        Instant::now() + Duration::from_secs(30),
        &cancellation,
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
