//! On-demand GPU allocation for a live Waifu still-image job.
use crate::engines::still::waifu2x::plan::Waifu2xDevice;
use crate::ipc::cancel::frames::Cancellation;
use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Condvar, Mutex, OnceLock};
use std::time::{Duration, Instant};

struct Pending {
    count: usize,
    generation: u64,
    reply: Option<Vec<Waifu2xDevice>>,
}

static EXCHANGE: OnceLock<(Mutex<HashMap<String, Pending>>, Condvar)> = OnceLock::new();
static GENERATION: AtomicU64 = AtomicU64::new(1);

fn exchange() -> &'static (Mutex<HashMap<String, Pending>>, Condvar) {
    EXCHANGE.get_or_init(|| (Mutex::new(HashMap::new()), Condvar::new()))
}

/// The pending entry exists only while the job is waiting for Qt's scheduler.
pub(crate) fn allocate(
    id: &str,
    count: usize,
    cancel: &Cancellation,
) -> Result<Vec<Waifu2xDevice>, String> {
    let (lock, changed) = exchange();
    let mut pending = lock.lock().map_err(|_| "GPU exchange is poisoned")?;
    if pending.contains_key(id) {
        return Err("GPU allocation is already pending".into());
    }
    let generation = GENERATION.fetch_add(1, Ordering::Relaxed);
    pending.insert(
        id.to_owned(),
        Pending {
            count,
            generation,
            reply: None,
        },
    );
    let deadline = Instant::now() + Duration::from_secs(60);
    loop {
        if cancel.is_cancelled() {
            pending.remove(id);
            return Err("image job cancelled while waiting for GPU allocation".into());
        }
        if let Some(reply) = pending.get_mut(id).and_then(|entry| entry.reply.take()) {
            pending.remove(id);
            return Ok(reply);
        }
        if Instant::now() >= deadline {
            pending.remove(id);
            return Err("GPU allocation timed out".into());
        }
        // The registry lock is released while waiting; no child or GUI request
        // is run while holding it.
        pending = changed
            .wait_timeout(pending, Duration::from_millis(100))
            .map_err(|_| "GPU exchange is poisoned")?
            .0;
    }
}

pub(crate) fn poll(id: &str) -> Result<(usize, u64), String> {
    let pending = exchange()
        .0
        .lock()
        .map_err(|_| "GPU exchange is poisoned")?;
    Ok(pending
        .get(id)
        .filter(|entry| entry.reply.is_none())
        .map_or((0, 0), |entry| (entry.count, entry.generation)))
}

pub(crate) fn reply(id: &str, generation: u64, devices: Vec<Waifu2xDevice>) -> Result<(), String> {
    let (lock, changed) = exchange();
    let mut pending = lock.lock().map_err(|_| "GPU exchange is poisoned")?;
    let entry = pending
        .get_mut(id)
        .ok_or("GPU allocation is no longer pending")?;
    if entry.generation != generation || entry.reply.is_some() || devices.len() != entry.count {
        return Err("invalid GPU allocation reply".into());
    }
    entry.reply = Some(devices);
    changed.notify_all();
    Ok(())
}
