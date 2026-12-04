//! Force-retry signals for active Waifu still-image jobs.
use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

struct Entry {
    engine: &'static str,
    generation: Arc<AtomicU64>,
}

static ACTIVE: OnceLock<Mutex<HashMap<String, Entry>>> = OnceLock::new();

pub(crate) struct Lease {
    id: String,
    pub(crate) generation: Arc<AtomicU64>,
}

impl Lease {
    pub(crate) fn register(id: &str) -> Result<Self, String> {
        Self::register_for(id, "waifu2x-ncnn-vulkan")
    }

    pub(crate) fn register_for(id: &str, engine: &'static str) -> Result<Self, String> {
        let mut active = ACTIVE.get_or_init(Default::default).lock()
            .map_err(|_| "waifu retry registry is poisoned")?;
        if active.contains_key(id) {
            return Err("waifu retry request is already active".into());
        }
        let generation = Arc::new(AtomicU64::new(0));
        active.insert(id.to_owned(), Entry { engine, generation: Arc::clone(&generation) });
        Ok(Self { id: id.to_owned(), generation })
    }

    pub(crate) fn current(&self) -> u64 {
        self.generation.load(Ordering::Acquire)
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        // The registry lock protects only registration and signalling, never a child process.
        if let Some(registry) = ACTIVE.get() {
            if let Ok(mut active) = registry.lock() {
                active.remove(&self.id);
            }
        }
    }
}

pub(crate) fn force_all() -> Result<usize, String> {
    force_for("waifu2x-ncnn-vulkan")
}

pub(crate) fn force_for(engine: &str) -> Result<usize, String> {
    let active = ACTIVE.get_or_init(Default::default).lock()
        .map_err(|_| "waifu retry registry is poisoned")?;
    let mut count = 0;
    for entry in active.values().filter(|entry| entry.engine == engine) {
        entry.generation.fetch_add(1, Ordering::AcqRel);
        count += 1;
    }
    Ok(count)
}
