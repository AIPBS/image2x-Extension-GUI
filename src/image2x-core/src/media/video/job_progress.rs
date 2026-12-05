//! Job-scoped progress for non-interpolating video preparation and scaling.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::Instant;

use serde_json::{json, Value};

#[derive(Clone)]
struct State {
    instance: u64,
    revision: u64,
    stage: String,
    completed: u64,
    total: u64,
    units: &'static str,
    directory: Option<PathBuf>,
    pass: Option<usize>,
    passes: Option<usize>,
    attempt: Option<u64>,
    segment_start: Option<u32>,
    segment_duration: Option<u32>,
    video_duration: Option<u32>,
    video_completed: Option<u32>,
    automatic_uhd: bool,
    uhd_notice: Arc<AtomicBool>,
    started: Instant,
}

static ACTIVE: OnceLock<Mutex<HashMap<String, State>>> = OnceLock::new();
static NEXT_INSTANCE: AtomicU64 = AtomicU64::new(1);

/// The coordinator owns this lease until the entire job and all children finish.
pub(crate) struct Lease(String);

/// Per-pass position reported by the shared engine callbacks.
struct Pass {
    index: usize,
    count: usize,
    attempt: Option<u64>,
}

impl Lease {
    pub(crate) fn register(id: &str) -> Result<Self, String> {
        Self::register_with_notice(id, Arc::new(AtomicBool::new(false)))
    }

    pub(crate) fn register_with_notice(
        id: &str,
        uhd_notice: Arc<AtomicBool>,
    ) -> Result<Self, String> {
        if id.is_empty() {
            return Err("video progress job id is missing".into());
        }
        // The registry only protects snapshots; neither media I/O nor child
        // execution occurs while this lock is held.
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "video progress registry is poisoned")?;
        if active.contains_key(id) {
            return Err("video progress job is already active".into());
        }
        active.insert(
            id.to_owned(),
            State {
                instance: NEXT_INSTANCE.fetch_add(1, Ordering::Relaxed),
                revision: 0,
                stage: "preparing".into(),
                completed: 0,
                total: 0,
                units: "none",
                directory: None,
                pass: None,
                passes: None,
                attempt: None,
                segment_start: None,
                segment_duration: None,
                video_duration: None,
                video_completed: None,
                automatic_uhd: false,
                uhd_notice,
                started: Instant::now(),
            },
        );
        Ok(Self(id.to_owned()))
    }

    fn change(&self, update: impl FnOnce(&mut State)) -> Result<(), String> {
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "video progress registry is poisoned")?;
        let state = active
            .get_mut(&self.0)
            .ok_or("video progress is unavailable")?;
        update(state);
        state.revision = state.revision.wrapping_add(1);
        Ok(())
    }

    /// Remember automatic UHD detection for the lifetime of the video job.
    pub(crate) fn mark_automatic_uhd(&self) -> Result<(), String> {
        self.change(|state| {
            state.automatic_uhd = true;
            state.uhd_notice.store(true, Ordering::Release);
        })
    }

    /// Read the job-level signal before dropping the lease.
    pub(crate) fn automatic_uhd(&self) -> Result<bool, String> {
        let active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "video progress registry is poisoned")?;
        Ok(active
            .get(&self.0)
            .ok_or("video progress is unavailable")?
            .automatic_uhd)
    }

    /// Set a non-frame stage without inventing a percentage or frame rate.
    pub(crate) fn stage(&self, stage: &str) -> Result<(), String> {
        self.change(|state| {
            state.stage = stage.into();
            state.completed = 0;
            state.total = 0;
            state.units = "none";
            state.directory = None;
            state.pass = None;
            state.passes = None;
            state.attempt = None;
            state.started = Instant::now();
        })
    }

    /// Observe an owned frame directory while its supervised child is running.
    pub(crate) fn extraction(&self, directory: &Path, total: u64) -> Result<(), String> {
        self.change(|state| {
            state.stage = "extracting".into();
            state.completed = 0;
            state.total = total;
            state.units = "frames";
            state.directory = Some(directory.to_path_buf());
            state.pass = None;
            state.passes = None;
            state.attempt = None;
            state.started = Instant::now();
        })
    }

    /// Adapt the shared engine's per-pass callback without retaining its paths.
    pub(crate) fn scale_pass(
        &self,
        pass: usize,
        passes: usize,
        attempt: u64,
        directory: &Path,
        total: u64,
        completed: bool,
    ) -> Result<(), String> {
        self.frame_pass(
            "scaling",
            Pass {
                index: pass,
                count: passes,
                attempt: Some(attempt),
            },
            directory,
            total,
            completed,
        )
    }

    /// Observe an interpolation pass without claiming an unknown retry number.
    pub(crate) fn interpolation_pass(
        &self,
        pass: usize,
        passes: usize,
        directory: &Path,
        total: u64,
        completed: bool,
    ) -> Result<(), String> {
        self.frame_pass(
            "interpolating",
            Pass {
                index: pass,
                count: passes,
                attempt: None,
            },
            directory,
            total,
            completed,
        )
    }

    fn frame_pass(
        &self,
        stage: &str,
        pass: Pass,
        directory: &Path,
        total: u64,
        completed: bool,
    ) -> Result<(), String> {
        self.change(|state| {
            if state.stage != stage
                || state.pass != Some(pass.index)
                || state.attempt != pass.attempt
            {
                state.started = Instant::now();
            }
            state.stage = stage.into();
            state.units = "frames";
            state.pass = Some(pass.index);
            state.passes = Some(pass.count);
            state.attempt = pass.attempt;
            state.total = total;
            state.completed = if completed { total } else { 0 };
            state.directory = if completed {
                None
            } else {
                Some(directory.to_path_buf())
            };
        })
    }

    /// Report completed video seconds, not frame count, after a clip commits.
    pub(crate) fn segment(
        &self,
        start: u32,
        duration: u32,
        video_duration: u32,
        completed: bool,
    ) -> Result<(), String> {
        let end = start
            .checked_add(duration)
            .ok_or("video segment progress overflow")?;
        if end > video_duration {
            return Err("video segment progress exceeds duration".into());
        }
        self.change(|state| {
            state.stage = "segment_assembly".into();
            state.units = "seconds";
            state.completed = u64::from(if completed { end } else { start });
            state.total = u64::from(video_duration);
            state.directory = None;
            state.pass = None;
            state.passes = None;
            state.attempt = None;
            state.segment_start = Some(start);
            state.segment_duration = Some(duration);
            state.video_duration = Some(video_duration);
            state.video_completed = Some(if completed { end } else { start });
            state.started = Instant::now();
        })
    }

    /// Keep the outer video position visible while the current segment runs.
    pub(crate) fn segment_context(
        &self,
        start: u32,
        duration: u32,
        video_duration: u32,
    ) -> Result<(), String> {
        let end = start
            .checked_add(duration)
            .ok_or("video segment progress overflow")?;
        if end > video_duration {
            return Err("video segment progress exceeds duration".into());
        }
        self.change(|state| {
            state.segment_start = Some(start);
            state.segment_duration = Some(duration);
            state.video_duration = Some(video_duration);
            state.video_completed = Some(start);
        })
    }

    /// EOF extraction has no known time span until it completes.
    pub(crate) fn segment_indeterminate(&self) -> Result<(), String> {
        self.change(|state| {
            state.stage = "segment_assembly".into();
            state.completed = 0;
            state.total = 0;
            state.units = "none";
            state.directory = None;
            state.pass = None;
            state.passes = None;
            state.attempt = None;
            state.segment_start = None;
            state.segment_duration = None;
            state.video_duration = None;
            state.video_completed = None;
            state.started = Instant::now();
        })
    }

    pub(crate) fn frames_done(&self, count: u64) -> Result<(), String> {
        self.change(|state| {
            state.completed = count;
            state.total = count;
            state.directory = None;
        })
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        // The owner drops the lease only after its supervised children return.
        if let Some(registry) = ACTIVE.get() {
            if let Ok(mut active) = registry.lock() {
                active.remove(&self.0);
            }
        }
    }
}

/// Read a snapshot without holding the registry mutex during directory I/O.
pub(crate) fn poll(id: &str) -> Result<Value, String> {
    for _ in 0..3 {
        if let Some(result) = poll_once(id)? {
            return Ok(result);
        }
    }
    Err("video progress changed while being read".into())
}

fn poll_once(id: &str) -> Result<Option<Value>, String> {
    let state = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "video progress registry is poisoned")?
        .get(id)
        .cloned();
    let Some(state) = state else {
        return Ok(Some(json!({"active": false})));
    };
    let count = (|| -> Result<u64, String> {
        Ok(if let Some(directory) = &state.directory {
            let count = crate::engines::frame::pass::progress::count(directory)?;
            if state.total > 0 {
                count.min(state.total)
            } else {
                count
            }
        } else {
            state.completed
        })
    })();
    // A directory scan can overlap a retry, a segment transition, or job
    // removal. Recheck the identity and revision after I/O before reporting.
    let active = ACTIVE
        .get_or_init(Default::default)
        .lock()
        .map_err(|_| "video progress registry is poisoned")?;
    match active.get(id) {
        None => return Ok(Some(json!({"active": false}))),
        Some(current)
            if current.instance != state.instance || current.revision != state.revision =>
        {
            return Ok(None)
        }
        Some(_) => {}
    }
    drop(active);
    let count = count?;
    let seconds = state.started.elapsed().as_secs_f64();
    let fps = if state.directory.is_some() && state.units == "frames" && seconds > 0.0 && count > 0
    {
        Some(count as f64 / seconds)
    } else {
        None
    };
    let mut result = json!({"active": true, "stage": state.stage, "completed": count, "total": state.total,
        "units": state.units, "pass": state.pass, "passes": state.passes, "attempt": state.attempt,
        "segment_start_seconds": state.segment_start, "segment_duration_seconds": state.segment_duration,
        "video_duration_seconds": state.video_duration, "video_completed_seconds": state.video_completed, "fps": fps});
    if state.automatic_uhd {
        result["automatic_uhd"] = json!(true);
    }
    Ok(Some(result))
}
