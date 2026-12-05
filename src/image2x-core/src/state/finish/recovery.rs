//! Conservative interpretation of a prior Linux finish-action marker.

use std::io::{self, Read};
use std::os::unix::fs::MetadataExt;
use std::path::Path;

use serde_json::{json, Value};

fn boot_id(value: &str) -> bool {
    value.len() == 36
        && value.bytes().enumerate().all(|(index, byte)| {
            if matches!(index, 8 | 13 | 18 | 23) {
                byte == b'-'
            } else {
                byte.is_ascii_hexdigit()
            }
        })
}

// This file is positive evidence of a systemd shutdown record, not proof that
// it belongs to this application. Its absence never proves cancellation.
fn scheduled_record() -> &'static str {
    let file = match std::fs::File::open("/run/systemd/shutdown/scheduled") {
        Ok(file) => file,
        Err(_) => return "unknown",
    };
    let mut bytes = Vec::new();
    if file.take(4097).read_to_end(&mut bytes).is_err() || bytes.len() > 4096 {
        return "unknown";
    }
    let Ok(text) = std::str::from_utf8(&bytes) else {
        return "unknown";
    };
    let mut mode = None;
    let mut time = None;
    for line in text.lines() {
        if let Some(value) = line.strip_prefix("MODE=") {
            mode = Some(value);
        } else if let Some(value) = line.strip_prefix("USEC=") {
            time = value.parse::<u64>().ok().filter(|value| *value > 0);
        }
    }
    if matches!(mode, Some("poweroff" | "reboot" | "halt" | "kexec")) && time.is_some() {
        "record_present"
    } else {
        "unknown"
    }
}

pub(crate) fn inspect(marker: &Path, queue: &Path) -> Result<Value, String> {
    let entry = match std::fs::symlink_metadata(marker) {
        Ok(entry) => entry,
        Err(error) if error.kind() == io::ErrorKind::NotFound => {
            return Ok(json!({"notify": false, "uncertain": false}));
        }
        Err(error) => return Err(error.to_string()),
    };
    let queue_available = match std::fs::metadata(queue) {
        Ok(metadata) if metadata.is_file() => {
            let path = queue.to_str().ok_or("queue path is not UTF-8")?;
            let has_sections = std::fs::read(queue)
                .ok()
                .and_then(|bytes| crate::state::settings::qt_ini::parse(&bytes, false).ok())
                .is_some_and(|values| {
                    ["table_image", "table_gif", "table_video"]
                        .iter()
                        .all(|section| values.contains_key(&format!("{section}/rowCount")))
                });
            has_sections
                && crate::state::settings::store::execute(
                    &crate::state::settings::store::StorageRequest::LoadQueue {
                        path: path.to_owned(),
                    },
                )
                .is_ok()
        }
        Ok(_) => false,
        Err(error) if error.kind() == io::ErrorKind::NotFound => false,
        Err(error) => return Err(error.to_string()),
    };
    if !entry.file_type().is_file() {
        return Ok(json!({
            "notify": false, "uncertain": true, "queue_available": queue_available,
            "systemd_evidence": scheduled_record()
        }));
    }
    let file = std::fs::File::open(marker).map_err(|error| error.to_string())?;
    let opened = file.metadata().map_err(|error| error.to_string())?;
    // Recovery and a new guard share this lock. If a guard still owns it or
    // cleanup is unknown, the marker cannot be removed.
    let _gate = match crate::state::finish::gate::hold() {
        Ok(gate) => gate,
        Err(_) => {
            return Ok(json!({
                "notify": false, "uncertain": true, "queue_available": queue_available,
                "systemd_evidence": scheduled_record()
            }))
        }
    };
    let mut bytes = Vec::new();
    file.take(1025)
        .read_to_end(&mut bytes)
        .map_err(|error| error.to_string())?;
    let saved = bytes
        .strip_prefix(b"image2x-shutdown-v1\n")
        .and_then(|value| std::str::from_utf8(value).ok())
        .filter(|value| boot_id(value));
    let current = crate::state::boot::current().map_err(|error| error.to_string())?;
    if !boot_id(&current) {
        return Err("current boot identity is invalid; shutdown marker retained".into());
    }
    let rebooted = saved.is_some_and(|value| value != current);
    if rebooted && queue_available {
        let current_marker =
            std::fs::symlink_metadata(marker).map_err(|error| error.to_string())?;
        if !current_marker.is_file()
            || current_marker.dev() != opened.dev()
            || current_marker.ino() != opened.ino()
        {
            return Err("shutdown marker changed during recovery; marker retained".into());
        }
        std::fs::remove_file(marker).map_err(|error| error.to_string())?;
        return Ok(json!({"notify": true, "uncertain": false, "queue_available": true}));
    }
    Ok(json!({
        "notify": false,
        "uncertain": true,
        "queue_available": queue_available,
        "systemd_evidence": scheduled_record()
    }))
}
