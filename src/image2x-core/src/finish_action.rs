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
    Execute { action: u8 },
}

pub fn execute(id: &str, request: FinishAction) -> Result<Value, String> {
    let (action, countdown) = match request {
        FinishAction::Countdown { action } => (action, true),
        FinishAction::Execute { action } => (action, false),
    };
    let argument = match action {
        1 => "poweroff",
        2 => "suspend",
        3 => "hibernate",
        4 => "reboot",
        _ => return Err("unknown finish action".into()),
    };
    if countdown {
        // The request thread owns the delay; terminating the core cancels it.
        thread::sleep(Duration::from_secs(60));
        return Ok(json!({"action": action, "save_queue": action == 1 || action == 4}));
    }
    // The supervisor owns the process group and drains its pipes until exit or timeout.
    let cancellation = crate::frame_cancel::Cancellation::register(id)?;
    let result = crate::frame_process::run(
        Path::new("systemctl"),
        &[argument.to_owned()],
        Path::new("/"),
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
