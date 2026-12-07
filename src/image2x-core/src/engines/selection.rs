//! Round-robin GPU selection shared by every engine and workload.

use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Gpu {
    pub id: String,
    pub tile: String,
    #[serde(default = "enabled")]
    pub enabled: bool,
}

fn enabled() -> bool {
    true
}

/// Omission selects the legacy exchange; a supplied snapshot must be an array.
pub(crate) fn deserialize_snapshot<'de, D: serde::Deserializer<'de>>(
    deserializer: D,
) -> Result<Option<Vec<Gpu>>, D::Error> {
    Vec::<Gpu>::deserialize(deserializer).map(Some)
}

#[derive(Debug, Deserialize)]
pub struct Request {
    #[serde(default = "default_engine")]
    pub engine: String,
    pub gpus: Vec<Gpu>,
}

#[derive(Debug, Serialize)]
pub struct Selected {
    pub gpu: String,
    pub tile: u32,
    pub next_cursor: usize,
}

fn default_engine() -> String {
    "Real-ESRGAN".to_owned()
}

/// Each engine keeps one cursor so every workload shares the same rotation.
fn cursors() -> &'static Mutex<HashMap<String, usize>> {
    static CURSORS: OnceLock<Mutex<HashMap<String, usize>>> = OnceLock::new();
    CURSORS.get_or_init(|| Mutex::new(HashMap::new()))
}

pub fn select(request: Request) -> Result<Selected, String> {
    // Hold the cursor lock only for selection, never while an engine runs.
    let mut cursors = cursors()
        .lock()
        .map_err(|_| "GPU cursors are poisoned")?;
    let cursor = cursors
        .get(&request.engine)
        .copied()
        .unwrap_or(0);
    let selected = select_at(&request.engine, &request.gpus, cursor)?;
    cursors.insert(request.engine, selected.next_cursor);
    Ok(selected)
}

/// Skips disabled devices from the cursor and advances past the chosen one.
pub(crate) fn select_at(engine: &str, gpus: &[Gpu], cursor: usize) -> Result<Selected, String> {
    let count = gpus.len();
    if count == 0 {
        return Err(format!("no enabled {engine} GPU"));
    }
    let mut cursor = cursor % count;
    for _ in 0..count {
        let selected = &gpus[cursor];
        cursor = (cursor + 1) % count;
        if selected.enabled {
            let tile = selected
                .tile
                .trim()
                .parse::<u32>()
                .map_err(|_| format!("invalid {engine} GPU tile"))?;
            if selected.id.is_empty() {
                return Err(format!("invalid {engine} GPU ID"));
            }
            return Ok(Selected {
                gpu: selected.id.clone(),
                tile,
                next_cursor: cursor,
            });
        }
    }
    Err(format!("no enabled {engine} GPU"))
}

#[cfg(test)]
mod tests {
    use super::{select_at, Gpu};

    fn gpu(id: &str, tile: &str, enabled: bool) -> Gpu {
        Gpu {
            id: id.into(),
            tile: tile.into(),
            enabled,
        }
    }

    #[test]
    fn skips_disabled_devices_and_wraps() {
        let gpus = vec![
            gpu("0", "100", false),
            gpu("1", "64", true),
            gpu("2", "32", true),
        ];
        let selected = select_at("Real-CUGAN", &gpus, 0).expect("enabled device");
        assert_eq!((selected.gpu.as_str(), selected.tile), ("1", 64));
        assert_eq!(selected.next_cursor, 2);
        let selected = select_at("Real-CUGAN", &gpus, selected.next_cursor).expect("next device");
        assert_eq!((selected.gpu.as_str(), selected.tile), ("2", 32));
        assert_eq!(selected.next_cursor, 0);
    }

    #[test]
    fn rejects_incomplete_device_lists() {
        assert!(select_at("SRMD", &[], 0).is_err());
        assert!(select_at("SRMD", &[gpu("0", "64", false)], 0).is_err());
        assert!(select_at("SRMD", &[gpu("", "64", true)], 0).is_err());
        assert!(select_at("SRMD", &[gpu("0", "tile", true)], 0).is_err());
    }
}
