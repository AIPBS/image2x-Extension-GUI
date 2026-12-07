//! On-demand SRMD still-image device exchange.
use crate::ipc::cancel::frames::Cancellation;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Condvar, Mutex, OnceLock};
use std::time::{Duration, Instant};

struct Slot {
    pending: Option<usize>,
    device: Option<(String, String)>,
    generation: u64,
    configured_devices: Option<Vec<String>>,
    configured_tile: Option<String>,
}
static GENERATION: AtomicU64 = AtomicU64::new(1);
static SLOTS: OnceLock<(Mutex<HashMap<String, Slot>>, Condvar)> = OnceLock::new();
fn slots() -> &'static (Mutex<HashMap<String, Slot>>, Condvar) {
    SLOTS.get_or_init(|| (Mutex::new(HashMap::new()), Condvar::new()))
}

pub(crate) struct Lease {
    id: String,
    selection: Option<(String, Vec<crate::engines::selection::Gpu>)>,
}
impl Lease {
    /// A snapshot belongs to the job; the shared cursor is locked only during selection.
    pub(crate) fn selected(
        id: &str,
        engine: &str,
        devices: Vec<crate::engines::selection::Gpu>,
    ) -> Self {
        Self { id: id.to_owned(), selection: Some((engine.to_owned(), devices)) }
    }
    pub(crate) fn register(id: &str) -> Result<Self, String> {
        Self::register_with_devices(id, None)
    }
    pub(crate) fn register_with_devices(
        id: &str,
        devices: Option<(Vec<String>, String)>,
    ) -> Result<Self, String> {
        let (lock, _) = slots();
        let mut slots = lock.lock().map_err(|_| "GPU exchange lock poisoned")?;
        if slots.contains_key(id) {
            return Err("GPU exchange already active".into());
        }
        let (configured_devices, configured_tile) = match devices {
            Some((devices, tile)) => (Some(devices), Some(tile)),
            None => (None, None),
        };
        slots.insert(
            id.to_owned(),
            Slot {
                pending: None,
                device: None,
                generation: 0,
                configured_devices,
                configured_tile,
            },
        );
        Ok(Self { id: id.to_owned(), selection: None })
    }
    pub(crate) fn request(
        &self,
        stage: usize,
        cancellation: &Cancellation,
        timeout_ms: u64,
    ) -> Result<(String, String), String> {
        if let Some((engine, devices)) = &self.selection {
            if cancellation.is_cancelled() {
                return Err("image job cancelled".into());
            }
            let selected = crate::engines::selection::select(crate::engines::selection::Request {
                engine: engine.clone(),
                gpus: devices.clone(),
            })?;
            return Ok((selected.gpu, selected.tile.to_string()));
        }
        let (lock, changed) = slots();
        let deadline = Instant::now()
            .checked_add(Duration::from_millis(timeout_ms))
            .ok_or("GPU allocation deadline is invalid")?;
        let mut slots = lock.lock().map_err(|_| "GPU exchange lock poisoned")?;
        let slot = slots
            .get_mut(&self.id)
            .ok_or("GPU exchange is unavailable")?;
        slot.pending = Some(stage);
        slot.device = None;
        slot.generation = GENERATION.fetch_add(1, Ordering::Relaxed);
        loop {
            if cancellation.is_cancelled() {
                return Err("image job cancelled".into());
            }
            let slot = slots
                .get_mut(&self.id)
                .ok_or("GPU exchange is unavailable")?;
            if let Some(device) = slot.device.take() {
                slot.pending = None;
                return Ok(device);
            }
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err("GPU allocation timed out".into());
            }
            slots = changed
                .wait_timeout(slots, remaining.min(Duration::from_millis(100)))
                .map_err(|_| "GPU exchange lock poisoned")?
                .0;
        }
    }
}
impl Drop for Lease {
    fn drop(&mut self) {
        // The exchange outlives every allocation wait but never holds its lock while a child runs.
        if self.selection.is_none() {
            if let Ok(mut map) = slots().0.lock() {
                map.remove(&self.id);
            }
        }
    }
}
pub(crate) fn poll(id: &str) -> Result<Value, String> {
    let map = slots().0.lock().map_err(|_| "GPU exchange lock poisoned")?;
    let pending = map
        .get(id)
        .filter(|slot| slot.device.is_none() && slot.pending.is_some());
    // Only this backend encodes the allocation; callers read it when ready.
    Ok(
        json!({"ready": pending.is_some(), "stage": pending.and_then(|slot| slot.pending),
        "generation": pending.map(|slot| slot.generation),
        "devices": pending.and_then(|slot| slot.configured_devices.as_ref()),
        "tile": pending.and_then(|slot| slot.configured_tile.as_ref())}),
    )
}
pub(crate) fn supply(
    id: &str,
    stage: usize,
    generation: u64,
    gpu: String,
    tile: String,
) -> Result<Value, String> {
    if gpu.is_empty() || tile.parse::<u32>().is_err() {
        return Err("invalid GPU allocation".into());
    }
    let (lock, changed) = slots();
    let mut map = lock.lock().map_err(|_| "GPU exchange lock poisoned")?;
    let slot = map.get_mut(id).ok_or("GPU exchange is unavailable")?;
    if slot.pending != Some(stage) || slot.generation != generation || slot.device.is_some() {
        return Err("GPU allocation request is no longer pending".into());
    }
    slot.device = Some((gpu, tile));
    changed.notify_all();
    Ok(json!({"accepted": true}))
}
