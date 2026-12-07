//! One cancellable finish transaction spanning countdown, snapshot, and power.

use std::collections::HashMap;
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex, OnceLock};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::ipc::cancel::frames::Cancellation;
use crate::state::finish::action::FinishQueue;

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
                    crate::state::finish::guard::mark_cleanup_unconfirmed();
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
    let token = begin(id, action)?;
    Ok(json!({"snapshot_required":matches!(action, 1 | 4), "commit_token":token}))
}

/// Failure of one advance request, split by the phase the owner must report.
pub(crate) enum AdvanceError {
    Countdown(String),
    Perform(String),
}

/// Run the countdown and then either hand the snapshot back or perform the power
/// action. The owner never decides which of the two the action needs.
pub(crate) fn advance(id: &str, action: u8, application: &Path) -> Result<Value, AdvanceError> {
    let token = begin(id, action).map_err(AdvanceError::Countdown)?;
    if matches!(action, 1 | 4) {
        return Ok(json!({"snapshot_required": true, "commit_token": token}));
    }
    complete(id, &token, None, application).map_err(AdvanceError::Perform)?;
    Ok(json!({"snapshot_required": false}))
}

/// Register one cancellable countdown and return its commit token.
fn begin(id: &str, action: u8) -> Result<String, String> {
    validate(id)?;
    if !(1..=4).contains(&action) {
        return Err("unknown finish action".into());
    }
    crate::state::finish::gate::check_ready()
        .map_err(|error| format!("finish action gate unavailable: {error}"))?;
    let flag = Arc::new(AtomicBool::new(false));
    let cleanup_confirmed = Arc::new(AtomicBool::new(true));
    let dispatch_may_have_started = Arc::new(AtomicBool::new(false));
    let sequence = loop {
        let current = NEXT_TOKEN.load(Ordering::Relaxed);
        let next = current
            .checked_add(1)
            .ok_or("finish token sequence exhausted")?;
        if NEXT_TOKEN
            .compare_exchange_weak(current, next, Ordering::Relaxed, Ordering::Relaxed)
            .is_ok()
        {
            break current;
        }
    };
    let token = format!("{}-{sequence}", std::process::id());
    {
        let mut entries = jobs()?;
        prune(&mut entries);
        if CLIENT_GONE.load(Ordering::Acquire) {
            return Err("finish client disconnected".into());
        }
        if crate::state::finish::guard::cleanup_is_unconfirmed() {
            return Err("previous finish child cleanup was not confirmed".into());
        }
        if entries.contains_key(id) {
            return Err("finish transaction already exists or was cancelled".into());
        }
        if entries
            .values()
            .any(|entry| matches!(entry, Entry::Active { .. }))
        {
            return Err("a finish action is already pending".into());
        }
        if entries.len() >= 4096 {
            return Err("too many finish transactions".into());
        }
        entries.insert(
            id.to_owned(),
            Entry::Active {
                action,
                phase: Phase::Countdown,
                changed: Instant::now(),
                flag: Arc::clone(&flag),
                token: token.clone(),
                cleanup_confirmed: Arc::clone(&cleanup_confirmed),
                dispatch_may_have_started: Arc::clone(&dispatch_may_have_started),
            },
        );
    }
    let mut guard = JobGuard {
        id: id.into(),
        flag: Arc::clone(&flag),
        cleanup_confirmed,
        dispatch_may_have_started,
        armed: true,
    };
    let cancellation = Cancellation::shared(Arc::clone(&flag));
    // The worker owns the token for the countdown and any power child; no registry lock is held.
    let deadline = Instant::now() + Duration::from_secs(60);
    while Instant::now() < deadline {
        if cancellation.is_cancelled() {
            return Err("finish action cancelled".into());
        }
        std::thread::sleep(
            Duration::from_millis(100).min(deadline.saturating_duration_since(Instant::now())),
        );
    }
    if cancellation.is_cancelled() {
        return Err("finish action cancelled".into());
    }
    let mut entries = jobs()?;
    match entries.get_mut(id) {
        Some(Entry::Active {
            phase,
            changed,
            flag,
            ..
        }) if !flag.load(Ordering::Acquire) => {
            *phase = Phase::AwaitingCommit;
            *changed = Instant::now();
            guard.armed = false;
            Ok(token)
        }
        _ => Err("finish action cancelled".into()),
    }
}

pub(crate) fn complete(
    id: &str,
    token: &str,
    queue: Option<FinishQueue>,
    application: &Path,
    file_list_changing: bool,
) -> Result<Value, String> {
    validate(id)?;
    if file_list_changing {
        return Err("the file list is changing; the finish action was cancelled".into());
    }
    let (action, flag, cleanup_confirmed, dispatch_may_have_started) = {
        let mut entries = jobs()?;
        prune(&mut entries);
        if CLIENT_GONE.load(Ordering::Acquire) {
            return Err("finish client disconnected".into());
        }
        match entries.get_mut(id) {
            Some(Entry::Active {
                action,
                phase,
                flag,
                token: expected,
                cleanup_confirmed,
                dispatch_may_have_started,
                ..
            }) if *phase == Phase::AwaitingCommit
                && !flag.load(Ordering::Acquire)
                && expected == token =>
            {
                *phase = Phase::Executing;
                (
                    *action,
                    Arc::clone(flag),
                    Arc::clone(cleanup_confirmed),
                    Arc::clone(dispatch_may_have_started),
                )
            }
            _ => return Err("finish transaction is unavailable or cancelled".into()),
        }
    };
    let _guard = JobGuard {
        id: id.into(),
        flag: Arc::clone(&flag),
        cleanup_confirmed: Arc::clone(&cleanup_confirmed),
        dispatch_may_have_started: Arc::clone(&dispatch_may_have_started),
        armed: true,
    };
    let cancellation = Cancellation::shared(flag);
    let (marker, queue) = if matches!(action, 1 | 4) {
        let mut queue = queue.ok_or("shutdown or restart requires a queue snapshot")?;
        queue.path = application
            .join("FilesList_W2xEX/FilesList_W2xEX_AutoSave.ini")
            .to_str()
            .ok_or("queue path is not UTF-8")?
            .to_owned();
        let marker = application
            .join("AutoShutDown_W2xEX")
            .to_str()
            .ok_or("marker path is not UTF-8")?
            .to_owned();
        (Some(marker), Some(queue))
    } else {
        if queue.is_some() {
            return Err("queue snapshot is not required for this action".into());
        }
        (None, None)
    };
    crate::state::finish::action::perform(
        action,
        marker,
        queue,
        application,
        &cancellation,
        Some(&cleanup_confirmed),
        Some(&dispatch_may_have_started),
    )
}

/// A cancellation tombstone also covers cancellation that arrives before registration.
pub(crate) fn cancel(id: &str) -> Result<Value, String> {
    validate(id)?;
    let mut entries = jobs()?;
    prune(&mut entries);
    if let Some(Entry::Active { flag, phase, .. }) = entries.get(id) {
        flag.store(true, Ordering::Release);
        if *phase != Phase::AwaitingCommit {
            // Wait without holding the registry lock. The worker signals only
            // after its guard has reaped the power child and cleaned up.
            let deadline = Instant::now() + Duration::from_secs(45);
            loop {
                let remaining = deadline.saturating_duration_since(Instant::now());
                if remaining.is_zero() {
                    return Err("finish cancellation cleanup was not confirmed".into());
                }
                let (next, timeout) = registry()
                    .changed
                    .wait_timeout(entries, remaining)
                    .map_err(|_| "finish transaction lock poisoned")?;
                entries = next;
                if !matches!(entries.get(id), Some(Entry::Active { .. })) {
                    return match entries.get(id) {
                        Some(Entry::Cancelled(_)) => Ok(json!({"cancelled":true})),
                        Some(Entry::Dispatched) => Err("the power request may already have been accepted; cancellation is unconfirmed".into()),
                        _ => Err("finish child cleanup was not confirmed".into()),
                    };
                }
                if timeout.timed_out() {
                    return Err("finish cancellation cleanup was not confirmed".into());
                }
            }
        }
    } else if matches!(entries.get(id), Some(Entry::Dispatched)) {
        return Err(
            "the power request may already have been accepted; cancellation is unconfirmed".into(),
        );
    } else if matches!(entries.get(id), Some(Entry::Unconfirmed(_)))
        || (!entries.contains_key(id) && crate::state::finish::guard::cleanup_is_unconfirmed())
    {
        return Err("finish child cleanup was not confirmed".into());
    } else if entries.len() >= 4096 && !entries.contains_key(id) {
        return Err("too many finish transactions".into());
    }
    // A delayed countdown cannot act without its fresh, per-attempt commit
    // token. Retaining cancellation briefly covers in-flight registration.
    entries.insert(id.to_owned(), Entry::Cancelled(Instant::now()));
    Ok(json!({"cancelled":true}))
}

pub(crate) fn client_disconnected() -> Result<(), String> {
    // Set the gate before locking so no new job can pass the disconnect race.
    CLIENT_GONE.store(true, Ordering::Release);
    let mut entries = jobs()?;
    for entry in entries.values_mut() {
        if let Entry::Active { flag, phase, .. } = entry {
            flag.store(true, Ordering::Release);
            if *phase == Phase::AwaitingCommit {
                *entry = Entry::Cancelled(Instant::now());
            }
        }
    }
    registry().changed.notify_all();
    Ok(())
}
