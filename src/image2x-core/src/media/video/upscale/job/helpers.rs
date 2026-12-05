//! Frame-rate handling for interpolated video output.

pub(crate) fn cache_settings(job: &super::Request) -> Result<serde_json::Value, String> {
    let mut settings = serde_json::to_value(job).map_err(|e| format!("video settings: {e}"))?;
    settings
        .as_object_mut()
        .ok_or("invalid video settings")?
        .remove("queue_row");
    Ok(settings)
}

pub(super) fn interpolation_state(
    row: Option<usize>,
) -> Result<std::sync::Arc<std::sync::atomic::AtomicBool>, String> {
    match row {
        Some(row) => crate::state::queue::slots::interpolation_state(row),
        None => Ok(std::sync::Arc::new(std::sync::atomic::AtomicBool::new(
            false,
        ))),
    }
}

pub(crate) fn interpolated_fps(fps: &str, multiple: u32) -> Result<String, String> {
    if multiple == 0 {
        return Err("invalid interpolation frame rate multiplier".into());
    }
    if let Some((numerator, denominator)) = fps.split_once('/') {
        let numerator: u64 = numerator.parse().map_err(|_| "invalid video frame rate")?;
        let denominator: u64 = denominator
            .parse()
            .map_err(|_| "invalid video frame rate")?;
        if numerator == 0 || denominator == 0 {
            return Err("invalid video frame rate".into());
        }
        Ok(format!(
            "{}/{}",
            numerator
                .checked_mul(u64::from(multiple))
                .ok_or("video frame rate overflow")?,
            denominator
        ))
    } else {
        let value: f64 = fps.parse().map_err(|_| "invalid video frame rate")?;
        let result = value * f64::from(multiple);
        if !result.is_finite() || result <= 0.0 {
            return Err("invalid video frame rate".into());
        }
        Ok(result.to_string())
    }
}
