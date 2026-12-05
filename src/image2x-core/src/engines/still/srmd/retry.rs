//! Force-retry signals for active SRMD still-image jobs.
use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

struct Entry {
    generation: Arc<AtomicU64>,
    video: bool,
}

static ACTIVE: OnceLock<Mutex<HashMap<String, Entry>>> = OnceLock::new();

pub(crate) struct Lease {
    id: String,
    pub(crate) generation: Arc<AtomicU64>,
}

impl Lease {
    pub(crate) fn register(id: &str) -> Result<Self, String> {
        Self::register_with_scope(id, false)
    }

    pub(crate) fn register_video(id: &str) -> Result<Self, String> {
        Self::register_with_scope(id, true)
    }

    fn register_with_scope(id: &str, video: bool) -> Result<Self, String> {
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "SRMD retry registry is poisoned")?;
        if active.contains_key(id) {
            return Err("SRMD retry request is already active".into());
        }
        let generation = Arc::new(AtomicU64::new(0));
        active.insert(
            id.to_owned(),
            Entry {
                generation: Arc::clone(&generation),
                video,
            },
        );
        Ok(Self {
            id: id.to_owned(),
            generation,
        })
    }

    pub(crate) fn current(&self) -> u64 {
        self.generation.load(Ordering::Acquire)
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        // The registry lock is never held while a child process is running.
        if let Some(registry) = ACTIVE.get() {
            if let Ok(mut active) = registry.lock() {
                active.remove(&self.id);
            }
        }
    }
}

pub(crate) fn force_all() -> Result<usize, String> {
    let active = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "SRMD retry registry is poisoned")?;
    let mut count = 0;
    for entry in active.values().filter(|entry| !entry.video) {
        entry.generation.fetch_add(1, Ordering::AcqRel);
        count += 1;
    }
    Ok(count)
}

pub(crate) fn force_job(id: &str) -> Result<bool, String> {
    let active = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "SRMD retry registry is poisoned")?;
    if let Some(entry) = active.get(id).filter(|entry| !entry.video) {
        entry.generation.fetch_add(1, Ordering::AcqRel);
        Ok(true)
    } else {
        Ok(false)
    }
}
