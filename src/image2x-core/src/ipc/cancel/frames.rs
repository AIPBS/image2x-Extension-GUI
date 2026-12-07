//! Processing cancellation reservations and completion/cancel race ordering.

use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

static ACTIVE: OnceLock<Mutex<HashMap<String, Arc<AtomicBool>>>> = OnceLock::new();

pub(crate) struct Cancellation {
    id: Mutex<Option<String>>,
    flag: Arc<AtomicBool>,
    interrupts: Vec<(Arc<AtomicU64>, u64)>,
}

impl Cancellation {
    pub(crate) fn local() -> Self {
        Self {
            id: Mutex::new(None),
            flag: Arc::new(AtomicBool::new(false)),
            interrupts: Vec::new(),
        }
    }

    pub(crate) fn shared(flag: Arc<AtomicBool>) -> Self {
        Self {
            id: Mutex::new(None),
            flag,
            interrupts: Vec::new(),
        }
    }

    /// A child shares the stop flag but can also be interrupted for a retry.
    pub(crate) fn interruptible(&self, generation: Arc<AtomicU64>, current: u64) -> Self {
        let mut interrupts = self.interrupts.clone();
        interrupts.push((generation, current));
        Self {
            id: Mutex::new(None),
            flag: Arc::clone(&self.flag),
            interrupts,
        }
    }

    pub(crate) fn register(id: &str) -> Result<Self, String> {
        // Hold the registry mutex only for registration/cancel/completion, never
        // across process execution or filesystem work. A separate socket can
        // therefore cancel a job even while its original client is blocked.
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "frame cancellation registry is poisoned")?;
        if active.contains_key(id) {
            return Err(format!("frame request id is already active: {id}"));
        }
        let token = Self {
            id: Mutex::new(Some(id.to_owned())),
            flag: Arc::new(AtomicBool::new(false)),
            interrupts: Vec::new(),
        };
        active.insert(id.to_owned(), Arc::clone(&token.flag));
        drop(active);
        // A queued stop may precede registration; no child starts before this check.
        if crate::state::queue_driver::job_stopped(id)? {
            token.flag.store(true, Ordering::Release);
        }
        Ok(token)
    }

    pub(crate) fn is_cancelled(&self) -> bool {
        self.flag.load(Ordering::Acquire)
            || self
                .interrupts
                .iter()
                .any(|(generation, current)| generation.load(Ordering::Acquire) != *current)
    }

    pub(crate) fn owns_id(&self, expected: &str) -> Result<bool, String> {
        let id = self
            .id
            .lock()
            .map_err(|_| "cancellation token is poisoned")?;
        Ok(id.as_deref() == Some(expected))
    }

    pub(crate) fn commit<T>(
        &self,
        action: impl FnOnce() -> Result<T, String>,
    ) -> Result<T, String> {
        // Locks cover the final filesystem operation, not copying or child execution.
        let mut id = self
            .id
            .lock()
            .map_err(|_| "cancellation token is poisoned")?;
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "frame cancellation registry is poisoned")?;
        if self.is_cancelled() {
            return Err("image processing cancelled".into());
        }
        if let Some(key) = id.take() {
            active.remove(&key);
        }
        action()
    }

    pub(crate) fn run_if_active<T>(
        &self,
        action: impl FnOnce() -> Result<T, String>,
    ) -> Result<T, String> {
        // Hold the registry only across publication to serialize cancellation.
        let _active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "frame cancellation registry is poisoned")?;
        if self.is_cancelled() {
            return Err("image processing cancelled".into());
        }
        action()
    }

    pub(crate) fn try_complete(&self) -> Result<bool, String> {
        // Completion and cancellation use the same mutex. Once success commits
        // here, cancel returns false. If cancel wins first, even a child that
        // already exited successfully must have its output rejected and cleaned.
        let mut id = self
            .id
            .lock()
            .map_err(|_| "cancellation token is poisoned")?;
        let registered = if let Some(key) = id.as_ref() {
            let registry = ACTIVE.get().ok_or("cancellation registry is unavailable")?;
            let mut active = registry
                .lock()
                .map_err(|_| "frame cancellation registry is poisoned")?;
            active.remove(key);
            id.take()
        } else {
            None
        };
        let cancelled = self.is_cancelled();
        drop(id);
        if cancelled {
            if let Some(key) = registered {
                crate::state::queue_driver::job_cancelled(&key)?;
            }
        }
        Ok(cancelled)
    }

    pub(crate) fn complete(&mut self) -> bool {
        self.try_complete().unwrap_or(true)
    }
}

impl Drop for Cancellation {
    fn drop(&mut self) {
        // Every return path, including validation failure, releases this ID.
        self.complete();
    }
}

pub(crate) fn cancel(target_id: &str) -> bool {
    let Some(registry) = ACTIVE.get() else {
        return false;
    };
    let Ok(active) = registry.lock() else {
        return false;
    };
    let Some(flag) = active.get(target_id) else {
        return false;
    };
    flag.store(true, Ordering::Release);
    true
}

pub(crate) fn while_active<T>(
    id: &str,
    action: impl FnOnce() -> Result<T, String>,
) -> Result<Option<T>, String> {
    // Serialize retry signalling with cancellation without holding the lock over process work.
    let active = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "frame cancellation registry is poisoned")?;
    match active.get(id) {
        Some(flag) if !flag.load(Ordering::Acquire) => action().map(Some),
        _ => Ok(None),
    }
}

pub(crate) fn check_registry() -> Result<(), String> {
    if let Some(registry) = ACTIVE.get() {
        drop(
            registry
                .lock()
                .map_err(|_| "frame cancellation registry is poisoned")?,
        );
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{cancel, Cancellation};

    #[test]
    fn cancellation_before_spawn_and_completion_races_are_ordered() {
        let mut token = Cancellation::register("cancel-before-spawn").unwrap();
        assert!(cancel("cancel-before-spawn"));
        assert!(token.is_cancelled());
        assert!(token.complete());
        assert!(!cancel("cancel-before-spawn"));

        let mut token = Cancellation::register("complete-before-cancel").unwrap();
        assert!(!token.complete());
        assert!(!cancel("complete-before-cancel"));
    }

    #[test]
    fn duplicate_ids_are_rejected_and_drop_releases_registration() {
        let token = Cancellation::register("duplicate-frame-id").unwrap();
        assert!(Cancellation::register("duplicate-frame-id").is_err());
        drop(token);
        assert!(!cancel("duplicate-frame-id"));
        assert!(Cancellation::register("duplicate-frame-id").is_ok());
    }
}
