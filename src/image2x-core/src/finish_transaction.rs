//! One cancellable finish transaction spanning countdown, snapshot, and power.

use std::collections::HashMap;
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex, OnceLock};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::finish_action::FinishQueue;
use crate::frame_cancel::Cancellation;

#[derive(Clone, Copy, PartialEq)]
enum Phase {
    Countdown,
    AwaitingCommit,
    Executing,
}

enum Entry {
    Cancelled(Instant),
    Unconfirmed(Instant),
    Dispatched,
    Active {
        action: u8,
        phase: Phase,
        changed: Instant,
        flag: Arc<AtomicBool>,
        token: String,
        cleanup_confirmed: Arc<AtomicBool>,
        dispatch_may_have_started: Arc<AtomicBool>,
    },
}

struct Registry {
    entries: Mutex<HashMap<String, Entry>>,
    changed: Condvar,
}

static JOBS: OnceLock<Registry> = OnceLock::new();
static NEXT_TOKEN: AtomicU64 = AtomicU64::new(0);
static CLIENT_GONE: AtomicBool = AtomicBool::new(false);

fn registry() -> &'static Registry {
    JOBS.get_or_init(|| Registry {
        entries: Mutex::new(HashMap::new()),
        changed: Condvar::new(),
    })
}

fn jobs() -> Result<std::sync::MutexGuard<'static, HashMap<String, Entry>>, String> {
    registry()
        .entries
        .lock()
        .map_err(|_| "finish transaction lock poisoned".into())
}

fn validate(id: &str) -> Result<(), String> {
    if id.is_empty() || id.len() > 128 {
        Err("invalid finish transaction id".into())
    } else {
        Ok(())
    }
}

fn prune(entries: &mut HashMap<String, Entry>) {
    entries.retain(|_, entry| !matches!(entry, Entry::Cancelled(time) | Entry::Unconfirmed(time) if time.elapsed() >= Duration::from_secs(120)));
    for entry in entries.values_mut() {
        if matches!(entry, Entry::Active {
            phase: Phase::AwaitingCommit,
            changed,
            ..
        } if changed.elapsed() >= Duration::from_secs(120))
        {
            *entry = Entry::Cancelled(Instant::now());
        }
    }
}

// The guard closes only its own entry after the child is reaped or saving fails.
struct JobGuard {
    id: String,
    flag: Arc<AtomicBool>,
    cleanup_confirmed: Arc<AtomicBool>,
    dispatch_may_have_started: Arc<AtomicBool>,
    armed: bool,
}

impl Drop for JobGuard {
    fn drop(&mut self) {
        if !self.armed {
            return;
        }
        if let Ok(mut entries) = jobs() {
            if matches!(entries.get(&self.id), Some(Entry::Active { flag, .. }) if Arc::ptr_eq(flag, &self.flag))
            {
                let entry = if !self.cleanup_confirmed.load(Ordering::Acquire) {
                    crate::finish_guard::mark_cleanup_unconfirmed();
                    Entry::Unconfirmed(Instant::now())
                } else if self.dispatch_may_have_started.load(Ordering::Acquire) {
                    Entry::Dispatched
                } else {
                    Entry::Cancelled(Instant::now())
                };
                entries.insert(self.id.clone(), entry);
                registry().changed.notify_all();
            }
        }
    }
}

pub(crate) fn countdown(id: &str, action: u8, _application: &Path) -> Result<Value, String> {
    validate(id)?;
    if !(1..=4).contains(&action) {
        return Err("unknown finish action".into());
    }
    crate::finish_gate::check_ready()
        .map_err(|error| format!("finish action gate unavailable: {error}"))?;
    let flag = Arc::new(AtomicBool::new(false));
    let cleanup_confirmed = Arc::new(AtomicBool::new(true));
    let dispatch_may_have_started = Arc::new(AtomicBool::new(false));
