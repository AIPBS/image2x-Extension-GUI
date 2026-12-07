//! Queue-owned forced retry accounting and signalling.

use serde_json::{json, Value};

use super::{with_driver, Mode};
use crate::state::queue::progress::{self, ProgressRequest};

pub(super) fn force_retry(
    animation_job: Option<String>,
    stop: bool,
    queue_id: Option<&str>,
) -> Result<Value, String> {
    with_driver(|driver| {
        if queue_id.is_some() && driver.queue_id.as_deref() != queue_id {
            return Ok(json!({"allowed": false}));
        }
        let enabled = driver.phase == 0 && !matches!(driver.mode, Mode::Idle | Mode::Finished);
        let animation_job = driver
            .workers
            .values()
            .find(|worker| worker.worker == "apng-image")
            .and_then(|worker| worker.id.clone())
            .or(animation_job.filter(|id| !id.is_empty()));
        if let Some(job) = animation_job {
            if !enabled || driver.stopped || stop {
                return Ok(json!({"allowed": false, "animation": true}));
            }
            let accepted = crate::engines::still::retry::force_job(&job)?;
            return Ok(json!({"allowed": true, "animation": true, "accepted": accepted}));
        }
        let decision = progress::execute(ProgressRequest::ForceRetry {
            enabled,
            attempts: driver.retry_attempts,
        })?;
        if !decision["allowed"].as_bool().unwrap_or(false) {
            return Ok(decision);
        }
        driver.retry_attempts = decision["attempts"]
            .as_u64()
            .and_then(|attempts| u32::try_from(attempts).ok())
            .ok_or("invalid retry count")?;
        // The driver lock orders phase changes with retry signalling, not process work.
        match crate::engines::force_retry::image(i64::from(driver.preparation.image_engine)) {
            Ok((family, jobs)) => Ok(
                json!({"allowed": true, "attempts": driver.retry_attempts, "family": family, "jobs": jobs}),
            ),
            Err(message) => {
                Ok(json!({"allowed": true, "attempts": driver.retry_attempts, "message": message}))
            }
        }
    })
}
