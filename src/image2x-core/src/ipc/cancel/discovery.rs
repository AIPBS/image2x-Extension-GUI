//! Discovery cancellation, including cancellation arriving before registration.

use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

use crate::ipc::cancel::frames::Cancellation;

struct Entry {
    flag: Arc<AtomicBool>,
    active: bool,
    created: Instant,
}

static REQUESTS: OnceLock<Mutex<HashMap<String, Entry>>> = OnceLock::new();

pub(crate) struct Reservation {
    id: String,
    pub(crate) cancellation: Cancellation,
}

pub(crate) fn register(id: &str) -> Result<Reservation, String> {
    let mut requests = REQUESTS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "discovery cancellation registry is unavailable")?;
    requests.retain(|_, entry| entry.active || entry.created.elapsed() < Duration::from_secs(180));
    let entry = requests.entry(id.to_owned()).or_insert_with(|| Entry {
        flag: Arc::new(AtomicBool::new(false)),
        active: false,
        created: Instant::now(),
    });
    if entry.active {
        return Err("discovery request id is already active".into());
    }
    entry.active = true;
    Ok(Reservation {
        id: id.to_owned(),
        cancellation: Cancellation::shared(Arc::clone(&entry.flag)),
    })
}

pub(crate) fn cancel(id: &str) -> Result<(), String> {
    let mut requests = REQUESTS
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "discovery cancellation registry is unavailable")?;
    requests.retain(|_, entry| entry.active || entry.created.elapsed() < Duration::from_secs(180));
    if !requests.contains_key(id) && requests.len() >= 4096 {
        return Err("discovery cancellation registry is full".into());
    }
    let entry = requests.entry(id.to_owned()).or_insert_with(|| Entry {
        flag: Arc::new(AtomicBool::new(false)),
        active: false,
        created: Instant::now(),
    });
    entry.flag.store(true, Ordering::Release);
    Ok(())
}

impl Drop for Reservation {
    fn drop(&mut self) {
        // The registry lock protects only token ownership, never filesystem work.
        if let Some(requests) = REQUESTS.get() {
            if let Ok(mut requests) = requests.lock() {
                requests.remove(&self.id);
            }
        }
    }
}
