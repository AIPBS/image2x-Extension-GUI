//! Presentation-independent progress and retry policy.

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum ProgressRequest {
    Advance {
        current: u64,
        finished: u64,
    },
    Estimate {
        elapsed: u64,
        finished: u64,
        total: u64,
        previous: u64,
        changed: bool,
    },
    ForceRetry {
        enabled: bool,
        attempts: u32,
    },
    AutoSkip {
        source_width: i32,
        source_height: i32,
        target_width: i32,
        target_height: i32,
    },
    Preflight {
        outcome: PreflightOutcome,
        source: Option<String>,
    },
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PreflightOutcome {
    CheckWritable,
    Failed,
    CleanupFailed,
    Skipped,
    Cancelled,
}

pub fn execute(request: ProgressRequest) -> Result<Value, String> {
    match request {
        ProgressRequest::Advance { current, finished } => Ok(json!({
            "current": current.checked_add(1).filter(|value| *value <= i32::MAX as u64).ok_or("progress overflow")?,
            "finished": finished.checked_add(1).ok_or("completed count overflow")?
        })),
        ProgressRequest::Estimate {
            elapsed,
            finished,
            total,
            previous,
            changed,
        } => {
            if elapsed == 0 || finished == 0 || total == 0 {
                return Ok(json!({"available": false}));
            }
            let eta = if changed {
                (u128::from(elapsed) * u128::from(total.saturating_sub(finished))
                    / u128::from(finished))
                .try_into()
                .map_err(|_| "remaining time overflow")?
            } else {
                previous.saturating_sub(u64::from(previous > 1))
            };
            Ok(json!({"available": true, "eta": eta}))
        }
        ProgressRequest::ForceRetry { enabled, attempts } => Ok(json!({
            "allowed": enabled,
            "attempts": if enabled {
                attempts.checked_add(1).filter(|n| *n <= i32::MAX as u32).ok_or("retry count overflow")?
            } else { attempts }
        })),
        ProgressRequest::AutoSkip {
            source_width,
            source_height,
            target_width,
            target_height,
        } => Ok(json!({
            "skip": source_width > 0 && source_height > 0
                && i64::from(target_width) * i64::from(target_height)
                    <= i64::from(source_width) * i64::from(source_height)
        })),
        ProgressRequest::Preflight { outcome, source } => {
            let (status, progress, proceed, diagnostic) = match outcome {
                PreflightOutcome::CheckWritable => {
                    let path = source
                        .filter(|path| !path.is_empty())
                        .ok_or("missing preflight source")?;
                    match crate::files::file_service::execute(
                        &crate::files::file_service::FileOperation::SourceDirectoryWritable {
                            path,
                        },
                    ) {
                        Ok(_) => ("", false, true, String::new()),
                        Err(error) => ("Failed", true, false, error.to_string()),
                    }
                }
                PreflightOutcome::Failed => ("Failed", true, false, String::new()),
                PreflightOutcome::CleanupFailed => ("Failed", false, false, String::new()),
                PreflightOutcome::Skipped => ("Skipped", true, false, String::new()),
                PreflightOutcome::Cancelled => ("Interrupted", false, false, String::new()),
            };
            Ok(
                json!({"status":status, "progress":progress, "proceed":proceed, "diagnostic":diagnostic}),
            )
        }
    }
}
