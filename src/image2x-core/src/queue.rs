//! Queue state transitions shared by all media types.

use serde::{Deserialize, Serialize};

/// Check queue-save eligibility or the selected destination without modifying the queue.
pub fn save_check(counts: [u32; 3], path: Option<&str>) -> Result<serde_json::Value, String> {
    if counts.iter().all(|count| *count == 0) {
        return Ok(serde_json::json!({"empty": true}));
    }
    if let Some(path) = path {
        if path.trim().is_empty() {
            return Err("empty destination".into());
        }
        let parent = std::path::Path::new(path)
            .parent()
            .filter(|parent| !parent.as_os_str().is_empty())
            .unwrap_or_else(|| std::path::Path::new("."));
        crate::file_service::check_writable(parent).map_err(|error| error.to_string())?;
    }
    Ok(serde_json::json!({"empty": false}))
}

#[derive(Debug, Deserialize, Serialize)]
pub struct SavedRow {
    pub name: String,
    pub status: String,
    pub path: String,
    pub resolution: String,
    pub height: String,
    pub width: String,
}

#[derive(Serialize)]
pub struct RestoreRow {
    pub kind: &'static str,
    pub index: usize,
    pub failed: bool,
    pub has_resolution: bool,
    #[serde(flatten)]
    pub row: SavedRow,
}

pub fn restore(tables: Vec<Vec<SavedRow>>) -> Result<Vec<RestoreRow>, String> {
    if tables.len() != 3 || tables.iter().map(Vec::len).sum::<usize>() > 1_000_000 {
        return Err("invalid saved file list".to_owned());
    }
    let mut result = Vec::new();
    for (kind, rows) in ["image", "gif", "video"].into_iter().zip(tables) {
        for (index, row) in rows.into_iter().enumerate() {
            let failed = row.status == "Failed";
            let has_resolution = !row.resolution.is_empty();
            result.push(RestoreRow {
                kind,
                index,
                failed,
                has_resolution,
                row,
            });
        }
    }
    Ok(result)
}

pub fn waiting_statuses(statuses: &[String], reprocess_finished: bool) -> Vec<String> {
    statuses
        .iter()
        .map(|status| {
            if status == "Finished, original file deleted"
                || (!reprocess_finished && status == "Finished")
            {
                status.clone()
            } else {
                "Waiting".to_owned()
            }
        })
        .collect()
}

/// Plan eligibility before and after interrupted jobs are reset to waiting.
pub fn plan(statuses: &[String], reprocess_finished: bool) -> (usize, Vec<bool>) {
    let eligible = |status: &str| {
        let status = status.to_lowercase();
        !status.contains("deleted") && (reprocess_finished || !status.contains("finished"))
    };
    let initial_count = statuses.iter().filter(|status| eligible(status)).count();
    let scheduled = waiting_statuses(statuses, reprocess_finished)
        .iter()
        .map(|status| eligible(status))
        .collect();
    (initial_count, scheduled)
}

/// Emit ordered image, animation and video rows, including progress-only rows.
pub fn phases(scheduled: &[bool], counts: &[usize]) -> Result<Vec<Vec<serde_json::Value>>, String> {
    if counts.is_empty() {
        return Ok(Vec::new());
    }
    if counts.len() != 3
        || counts.iter().try_fold(0usize, |sum, n| sum.checked_add(*n)) != Some(scheduled.len())
    {
        return Err("queue phase counts do not match the rows".into());
    }
    let mut offset = 0;
    let mut result = Vec::with_capacity(3);
    for &count in counts {
        let rows = scheduled[offset..offset + count]
            .iter()
            .enumerate()
            .map(|(row, run)| serde_json::json!({"row": row, "run": run}))
            .collect();
        result.push(rows);
        offset += count;
    }
    Ok(result)
}

/// Convert configured attempts to the additional retries used by frame jobs.
pub fn frame_retries(attempts: u32, auto_adjust: bool, multi_thread: bool) -> u32 {
    let attempts = if auto_adjust && multi_thread {
        attempts.max(6)
    } else {
        attempts
    };
    attempts.saturating_sub(1)
}

/// Classify rows for the final report without translating status strings.
pub fn summary(statuses: &[String], include_skipped: bool, popup: bool) -> serde_json::Value {
    let mut finished = 0;
    let mut skipped = 0;
    let mut failed = Vec::new();
    for (index, status) in statuses.iter().enumerate() {
        let status = status.to_lowercase();
        if popup && status.contains("finished") {
            finished += 1;
        } else if status.contains("fail") {
            failed.push(index);
        } else if popup && include_skipped && status.contains("skipped") {
            skipped += 1;
        }
    }
    serde_json::json!({
        "total": statuses.len(),
        "finished": finished,
        "skipped": skipped,
        "failed": failed
    })
}
