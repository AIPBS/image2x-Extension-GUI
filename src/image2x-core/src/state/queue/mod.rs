//! Queue state transitions shared by all media types.

pub mod output;
pub mod prepare;
pub mod progress;
pub mod slots;

use serde::{Deserialize, Serialize};

/// Plan a category removal without modifying the caller's queue snapshot.
pub fn remove_category(
    counts: [usize; 3],
    kind: usize,
    paths: &[String],
    resolutions: &[std::collections::BTreeMap<String, String>],
) -> Result<serde_json::Value, String> {
    if kind >= counts.len() || paths.len() != counts[kind] {
        return Err("invalid queue removal snapshot".into());
    }
    let mut kept: Vec<usize> = (0..resolutions.len()).collect();
    for path in paths {
        let mut index = 0;
        while index < kept.len() {
            let mut current = resolutions[kept[index]].clone();
            let fullpath = current.entry("fullpath".into()).or_default().clone();
            if fullpath == *path {
                kept.retain(|&entry| resolutions[entry] != current);
            }
            index += 1;
        }
    }
    let clear_all = counts
        .iter()
        .enumerate()
        .all(|(index, count)| index == kind || *count == 0);
    if clear_all {
        kept.clear();
    }
    Ok(serde_json::json!({"kept": kept, "clear_all": clear_all}))
}

/// Select the first active file using the context menu's media priority.
pub fn open_selection(selected: [i32; 3], counts: [usize; 3]) -> Result<serde_json::Value, String> {
    for kind in [0, 2, 1] {
        if selected[kind] >= 0 {
            let row = selected[kind] as usize;
            if row >= counts[kind] {
                return Err("selected file is no longer available".into());
            }
            return Ok(serde_json::json!({"selected": true, "kind": kind, "row": row}));
        }
    }
    Ok(serde_json::json!({"selected": false}))
}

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
        crate::files::service::check_writable(parent).map_err(|error| error.to_string())?;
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

/// Check that the displayed resolutions still match the permanent records.
pub fn validate_displays(
    tables: &[Vec<SavedRow>],
    records: &[crate::state::resolution::Record],
) -> Result<(), String> {
    let mut first = std::collections::HashMap::new();
    for record in records {
        first.entry(&record.fullpath).or_insert(record);
    }
    for row in tables.iter().flatten() {
        let expected = first.get(&row.path).map_or_else(String::new, |record| {
            format!("{}x{}", record.width, record.height)
        });
        if row.resolution != expected {
            return Err("Custom resolution display is out of date.".into());
        }
    }
    Ok(())
}

#[cfg(test)]
mod saved_display_tests {
    use super::{validate_displays, validate_restore, SavedRow};
    use crate::state::resolution::Record;

    #[test]
    fn display_uses_first_permanent_record_for_each_path() {
        let records = vec![
            Record { fullpath: "image.png".into(), width: "10".into(), height: "20".into() },
            Record { fullpath: "image.png".into(), width: "30".into(), height: "40".into() },
        ];
        let row = |resolution: &str| SavedRow {
            name: "image.png".into(), status: "Waiting".into(), path: "image.png".into(),
            resolution: resolution.into(), height: String::new(), width: String::new(),
        };
        assert!(validate_displays(&[vec![row("10x20")]], &records).is_ok());
        assert!(validate_displays(&[vec![row("30x40")]], &records).is_err());
        assert!(validate_displays(&[vec![row("")]], &[]).is_ok());
    }

    #[test]
    fn staged_restore_requires_matching_rows_and_resolutions() {
        let rows = serde_json::json!([{
            "kind": "image", "index": 0, "failed": false, "has_resolution": true,
            "name": "image.png", "status": "Waiting", "path": "image.png",
            "resolution": "10x20", "width": "10", "height": "20"
        }]);
        let records = vec![Record {
            fullpath: "image.png".into(), width: "10".into(), height: "20".into()
        }];
        assert!(validate_restore(&rows, &records).is_ok());
        assert!(validate_restore(&rows, &[]).is_err());
        let mut invalid = rows.clone();
        invalid[0]["index"] = serde_json::json!(1);
        assert!(validate_restore(&invalid, &records).is_err());
    }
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
            if row.path.trim().is_empty() || row.path.contains('\0') {
                return Err("saved file-list row has an invalid path".into());
            }
            if has_resolution
                && [row.width.as_str(), row.height.as_str()]
                    .iter()
                    .any(|value| value.trim().parse::<i32>().map_or(true, |size| size <= 0))
            {
                return Err("saved file-list row has invalid custom dimensions".into());
            }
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

/// Verify that a staged restore still represents the decoded saved list.
pub fn validate_restore(rows: &serde_json::Value, records: &[crate::state::resolution::Record]) -> Result<(), String> {
    let entries = rows.as_array().ok_or("invalid saved file list")?;
    let mut tables: Vec<Vec<SavedRow>> = vec![Vec::new(), Vec::new(), Vec::new()];
    for entry in entries {
        let kind = match entry.get("kind").and_then(serde_json::Value::as_str) {
            Some("image") => 0,
            Some("gif") => 1,
            Some("video") => 2,
            _ => return Err("invalid saved file list".into()),
        };
        tables[kind].push(serde_json::from_value(entry.clone())
            .map_err(|_| "invalid saved file list")?);
    }
    let restored = restore(tables)?;
    if serde_json::to_value(&restored).map_err(|error| error.to_string())? != *rows {
        return Err("invalid saved file list".into());
    }
    let expected: Vec<serde_json::Value> = restored.iter().filter(|row| row.has_resolution)
        .map(|row| serde_json::json!({"fullpath": row.row.path, "height": row.row.height, "width": row.row.width}))
        .collect();
    if serde_json::to_value(records).map_err(|error| error.to_string())? != serde_json::json!(expected) {
        return Err("invalid custom resolution response".into());
    }
    Ok(())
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
