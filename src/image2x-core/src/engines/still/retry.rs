//! Force-retry signals for active Waifu still-image jobs.
use std::collections::HashMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

struct Entry {
    engine: &'static str,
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
        Self::register_for(id, "waifu2x-ncnn-vulkan")
    }

    pub(crate) fn register_for(id: &str, engine: &'static str) -> Result<Self, String> {
        Self::register_with_scope(id, engine, false)
    }

    pub(crate) fn register_video(id: &str, engine: &'static str) -> Result<Self, String> {
        Self::register_with_scope(id, engine, true)
    }

    fn register_with_scope(id: &str, engine: &'static str, video: bool) -> Result<Self, String> {
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "waifu retry registry is poisoned")?;
        if active.contains_key(id) {
            return Err("waifu retry request is already active".into());
        }
        let generation = Arc::new(AtomicU64::new(0));
        active.insert(
            id.to_owned(),
            Entry {
                engine,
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
    let active = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "waifu retry registry is poisoned")?;
    let mut count = 0;
    for entry in active
        .values()
        .filter(|entry| !entry.video && entry.engine == engine)
    {
        entry.generation.fetch_add(1, Ordering::AcqRel);
        count += 1;
    }
    Ok(count)
}

pub(crate) fn force_job(id: &str) -> Result<bool, String> {
    if !id.starts_with("gif-") && !id.starts_with("apng-") {
        return Ok(false);
    }
    Ok(crate::ipc::cancel::frames::while_active(id, || {
        let active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "waifu retry registry is poisoned")?;
        if let Some(entry) = active.get(id).filter(|entry| {
            !entry.video
                && matches!(
                    entry.engine,
                    "waifu2x-ncnn-vulkan"
                        | "waifu2x-caffe"
                        | "waifu2x-converter"
                        | "anime4k"
                        | "realsr-ncnn-vulkan"
                        | "realesrgan-ncnn-vulkan"
                        | "realcugan-ncnn-vulkan"
                )
        }) {
            entry.generation.fetch_add(1, Ordering::AcqRel);
            return Ok(true);
        }
        drop(active);
        crate::engines::still::srmd::retry::force_job(id)
    })?
    .unwrap_or(false))
}
