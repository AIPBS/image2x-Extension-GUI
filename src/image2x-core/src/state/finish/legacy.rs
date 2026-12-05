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

pub(crate) struct Guard {
    id: String,
    job: Arc<Job>,
}

impl Guard {
    pub(crate) fn cleanup(&self) -> &AtomicBool {
        &self.job.cleanup_confirmed
    }

    pub(crate) fn dispatch(&self) -> &AtomicBool {
        &self.job.dispatch_may_have_started
    }
}

impl Drop for Guard {
    fn drop(&mut self) {
        if let Ok(mut jobs) = registry().jobs.lock() {
            self.job.done.store(true, Ordering::Release);
            if self.job.cleanup_confirmed.load(Ordering::Acquire)
                && !self.job.dispatch_may_have_started.load(Ordering::Acquire)
                && jobs
                    .get(&self.id)
                    .is_some_and(|job| Arc::ptr_eq(job, &self.job))
            {
                jobs.remove(&self.id);
            } else if !self.job.cleanup_confirmed.load(Ordering::Acquire) {
                crate::state::finish::guard::mark_cleanup_unconfirmed();
            }
            registry().changed.notify_all();
        }
    }
}

pub(crate) fn register(id: &str) -> Result<Guard, String> {
    let mut jobs = registry()
        .jobs
        .lock()
        .map_err(|_| "finish cleanup lock poisoned")?;
    if crate::state::finish::guard::cleanup_is_unconfirmed() {
        return Err("previous finish child cleanup was not confirmed".into());
    }
    if jobs.contains_key(id) {
        return Err("finish child cleanup was not confirmed".into());
    }
    let job = Arc::new(Job {
        done: AtomicBool::new(false),
        cleanup_confirmed: AtomicBool::new(true),
        dispatch_may_have_started: AtomicBool::new(false),
    });
    jobs.insert(id.to_owned(), Arc::clone(&job));
    Ok(Guard {
        id: id.to_owned(),
        job,
    })
}

/// Cancel any registered frame request, waiting for a legacy power child if present.
pub(crate) fn cancel(id: &str) -> Result<bool, String> {
    // Serialize lookup with finish registration so a cancellation cannot
    // acknowledge between the finish worker's check and its registration.
    let mut jobs = registry()
        .jobs
        .lock()
        .map_err(|_| "finish cleanup lock poisoned")?;
    let cancelled = crate::ipc::cancel::frames::cancel(id);
    let Some(job) = jobs.get(id).cloned() else {
        return Ok(cancelled);
    };
    if !cancelled && !job.done.load(Ordering::Acquire) {
        return Err("finish cancellation could not be registered".into());
    }
    let deadline = Instant::now() + Duration::from_secs(45);
    while !job.done.load(Ordering::Acquire) {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err("finish cancellation cleanup was not confirmed".into());
        }
        let (next, timeout) = registry()
            .changed
            .wait_timeout(jobs, remaining)
            .map_err(|_| "finish cleanup lock poisoned")?;
        jobs = next;
        if timeout.timed_out() && !job.done.load(Ordering::Acquire) {
            return Err("finish cancellation cleanup was not confirmed".into());
        }
    }
    if !job.cleanup_confirmed.load(Ordering::Acquire) {
        return Err("finish child cleanup was not confirmed".into());
    }
    if job.dispatch_may_have_started.load(Ordering::Acquire) {
        return Err(
            "the power request may already have been accepted; cancellation is unconfirmed".into(),
        );
    }
    Ok(cancelled)
}
