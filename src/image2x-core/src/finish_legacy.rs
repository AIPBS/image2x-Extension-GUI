//! Cleanup-aware cancellation for the original finish-action IPC.

use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex, OnceLock};
use std::time::{Duration, Instant};

struct Job {
    done: AtomicBool,
    cleanup_confirmed: AtomicBool,
    dispatch_may_have_started: AtomicBool,
}

struct Registry {
    jobs: Mutex<HashMap<String, Arc<Job>>>,
    changed: Condvar,
}

static REGISTRY: OnceLock<Registry> = OnceLock::new();

fn registry() -> &'static Registry {
    REGISTRY.get_or_init(|| Registry {
        jobs: Mutex::new(HashMap::new()),
        changed: Condvar::new(),
    })
}

