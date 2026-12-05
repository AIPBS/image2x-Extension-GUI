//! Segmented upscaling using the legacy video checkpoint and clip layout.

use std::cell::RefCell;
use std::collections::HashSet;
use std::ffi::OsString;
use std::fs::{self, OpenOptions};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::orchestration::{self, SegmentRequest};
use crate::media::video::scale::{self, Device, EngineRequest, EngineResult};
use crate::media::video::segment::progress::{self, Progress, SegmentAdvance, VideoConfig};
use crate::state::settings::qt_ini::{self, IniMap};
static ACTIVE: OnceLock<Mutex<HashSet<PathBuf>>> = OnceLock::new();
struct CheckpointLease(PathBuf);
impl CheckpointLease {
    fn acquire(path: &Path) -> Result<Self, String> {
        let parent = path
            .parent()
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or(Path::new("."));
        let path = fs::canonicalize(parent)
            .map_err(|e| format!("checkpoint directory: {e}"))?
            .join(path.file_name().ok_or("checkpoint filename is missing")?);
        // This lock protects only in-process reservations, never media work.
        let mut active = ACTIVE
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "video checkpoint reservation is poisoned")?;
        if !active.insert(path.clone()) {
            return Err("video checkpoint is already in use".into());
        }
        Ok(Self(path))
    }
}
impl Drop for CheckpointLease {
    fn drop(&mut self) {
        if let Some(active) = ACTIVE.get() {
            if let Ok(mut active) = active.lock() {
                active.remove(&self.0);
            }
        }
    }
}
/// The paths are legacy cache locations; the coordinator never deletes them.
pub(crate) struct Request {
    pub config: VideoConfig,
    pub duration: i32,
    pub segment_duration: i32,
    pub split_frames: PathBuf,
    pub scaled_frames: PathBuf,
}
/// A segment and its persisted clip directory.
pub(crate) struct Segment {
    pub start: i32,
    pub duration: i32,
    pub last_clip: i32,
    pub clips: PathBuf,
}
/// A legacy cache may lack enough evidence to reuse it safely.
pub(crate) enum RecoveryEvidence {
    Proven(u32, u32),
    Unproven(String),
}
/// Job-provided media operations. Implementations own any staging they create.
pub(crate) trait Stages {
    /// Return false when settings absent from the legacy checkpoint differ.
    fn validate_resume(&mut self, config: &IniMap) -> Result<bool, String>;
    /// Stable identity including source identity and all relevant job settings.
    fn independent_identity(&mut self) -> Result<String, String>;
    /// Report the retained legacy cache and the independently owned checkpoint.
    fn independent_cache(&mut self, original: &Path, checkpoint: &Path) -> Result<(), String>;
    /// Report an incompatible independent cache without changing it.
    fn retained_cache(&mut self, path: &Path) -> Result<(), String>;
    fn extract(&mut self, segment: &Segment, output: &Path) -> Result<(), String>;
    /// Stage all named frames in an owned workspace. On resume, scaled_cache is
    /// also supplied: recover partially moved frames without modifying either
    /// cache, and reject ambiguous or incompatible pass states.
    fn prepare_scale(
        &mut self,
        segment: &Segment,
        input: &Path,
        scaled_cache: Option<&Path>,
        names: &[OsString],
    ) -> Result<EngineRequest, String>;
    /// Establish segment ownership, frame completeness and compatible pass
    /// dimensions. Unproven or ambiguous caches are re-extracted.
    fn recovery_evidence(
        &mut self,
        segment: &Segment,
        input: &Path,
        scaled_cache: &Path,
        names: &[OsString],
    ) -> Result<RecoveryEvidence, String>;
    /// Extract this segment into a new owned workspace without modifying legacy
    /// caches. The returned input and workspace remain owned until assembly ends.
    fn extract_fresh(&mut self, segment: &Segment, reason: &str) -> Result<EngineRequest, String>;
    fn select_device(&mut self, pass: usize) -> Result<Device, String>;
    fn progress(
        &mut self,
        pass: usize,
        passes: usize,
        attempt: u64,
        source: &Path,
        output: &Path,
        complete: bool,
    ) -> Result<(), String>;
    /// Publish completed frames to the legacy scaled-frame location without
    /// overwriting unowned data. Keep the engine workspace until this returns.
    fn publish_frames(
        &mut self,
        segment: &Segment,
        result: &EngineResult,
        output: &Path,
    ) -> Result<(), String>;
    /// Publish only an owned clip; do not overwrite an unowned existing file.
    fn assemble_clip(
        &mut self,
        segment: &Segment,
        frames: &Path,
        clip: &Path,
    ) -> Result<(), String>;
    fn assemble_final(&mut self, clips: &[PathBuf]) -> Result<(), String>;
}
fn configuration(request: &Request, stages: &mut dyn Stages) -> Result<Option<PathBuf>, String> {
    let path = Path::new(&request.config.path);
    match OpenOptions::new().write(true).create_new(true).open(path) {
        Ok(file) => {
            drop(file);
            progress::initialize(&request.config)?;
        }
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
            let metadata =
                fs::symlink_metadata(path).map_err(|e| format!("video checkpoint: {e}"))?;
            if !metadata.file_type().is_file() {
                return Err("video checkpoint is not a regular file".into());
            }
        }
        Err(e) => return Err(format!("reserve video checkpoint: {e}")),
    }
    let bytes = fs::read(path).map_err(|e| format!("video checkpoint: {e}"))?;
    let map = match qt_ini::parse(&bytes, true) {
        Ok(map) => map,
        Err(_) => return Ok(None),
    };
    if !crate::media::video::segment::config::matches(&map, &request.config).unwrap_or(false) {
        return Ok(None);
    }
    if !stages.validate_resume(&map)? {
        return Ok(None);
    }
    let clips = match crate::media::video::segment::config::clips(&map) {
        Ok(clips) => clips,
        Err(_) => return Ok(None),
    };
    if !crate::media::video::segment::config::checkpoint_reusable(request, Path::new(clips))? {
        return Ok(None);
    }
    Ok(Some(PathBuf::from(clips)))
}
fn frames(
    directory: &Path,
    nested_scaled: Option<&Path>,
    allow_empty: bool,
) -> Result<Vec<OsString>, String> {
    let nested_name = if let Some(scaled) = nested_scaled {
        let input =
            fs::canonicalize(directory).map_err(|e| format!("video frame directory: {e}"))?;
        match scaled.parent() {
            Some(parent) => match fs::canonicalize(parent) {
                Ok(parent) if parent == input => scaled.file_name().map(OsString::from),
                Ok(_) => None,
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
                Err(error) => return Err(format!("scaled video cache parent: {error}")),
            },
            None => None,
        }
    } else {
        None
    };
    let mut names = Vec::new();
    for entry in fs::read_dir(directory).map_err(|e| format!("video frames: {e}"))? {
        let entry = entry.map_err(|e| format!("video frames: {e}"))?;
        let kind = entry.file_type().map_err(|e| format!("video frame: {e}"))?;
        if kind.is_dir() && nested_name.as_ref() == Some(&entry.file_name()) {
            continue;
        }
        if !kind.is_file()
            || entry
                .path()
                .extension()
                .and_then(|s| s.to_str())
                .is_none_or(|s| !s.eq_ignore_ascii_case("png"))
        {
            return Err("video frame cache contains a non-PNG file".into());
        }
        let file = fs::File::open(entry.path()).map_err(|e| format!("video frame: {e}"))?;
        png::Decoder::new(std::io::BufReader::new(file))
            .read_info()
            .map_err(|e| format!("invalid cached video frame: {e}"))?;
        names.push(entry.file_name());
    }
    if names.is_empty() && !allow_empty {
        return Err("video frame cache is empty".into());
    }
    names.sort();
    Ok(names)
}
fn dimensions(path: &Path) -> Result<(u32, u32), String> {
    let file = fs::File::open(path).map_err(|e| format!("video frame: {e}"))?;
    let reader = png::Decoder::new(std::io::BufReader::new(file))
        .read_info()
        .map_err(|e| format!("invalid video frame: {e}"))?;
    Ok((reader.info().width, reader.info().height))
}
fn fresh_workspace(engine: &EngineRequest, request: &Request, clips: &Path) -> Result<(), String> {
    let root =
        fs::canonicalize(&engine.workspace).map_err(|e| format!("fresh video workspace: {e}"))?;
    let input = fs::canonicalize(&engine.input).map_err(|e| format!("fresh video frames: {e}"))?;
    if input == root || !input.starts_with(&root) {
        return Err("fresh video frames are outside their owned workspace".into());
    }
    for path in [&request.split_frames, &request.scaled_frames, clips] {
        match fs::canonicalize(path) {
            Ok(existing) if existing.starts_with(&root) || root.starts_with(&existing) => {
                return Err("fresh video workspace overlaps a legacy cache".into())
            }
            Ok(_) => {}
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
            Err(error) => return Err(format!("legacy video cache: {error}")),
        }
    }
    Ok(())
}
fn same_file_bytes(left: &Path, right: &Path) -> Result<bool, String> {
    let mut left = fs::File::open(left).map_err(|e| format!("recovery cache: {e}"))?;
    let mut right = fs::File::open(right).map_err(|e| format!("recovery staging: {e}"))?;
    let mut a = [0u8; 65536];
    let mut b = [0u8; 65536];
    loop {
        let count = left
            .read(&mut a)
            .map_err(|e| format!("recovery cache: {e}"))?;
        right
            .read_exact(&mut b[..count])
            .map_err(|e| format!("recovery staging: {e}"))?;
        if a[..count] != b[..count] {
            return Ok(false);
        }
        if count == 0 {
            return Ok(right
                .read(&mut b[..1])
                .map_err(|e| format!("recovery staging: {e}"))?
                == 0);
        }
    }
}
fn clips(directory: &Path, last: i32) -> Result<Vec<PathBuf>, String> {
    let mut result = Vec::new();
    for number in 0..=last {
        let path = directory.join(format!("{number}.mp4"));
        let metadata =
            fs::metadata(&path).map_err(|e| format!("video clip {}: {e}", path.display()))?;
        if !metadata.is_file() || metadata.len() == 0 {
            return Err(format!(
                "video clip is empty or invalid: {}",
                path.display()
            ));
        }
        result.push(path);
    }
    Ok(result)
}
fn persist(
    cancel: &Cancellation,
    path: &str,
    segment: &Segment,
    scaled: bool,
) -> Result<(), String> {
    cancel.run_if_active(|| {
        progress::write(&Progress {
            path: path.into(),
            start_time: segment.start,
            split_complete: true,
            scale_complete: scaled,
            old_segment_duration: segment.duration,
            last_video_clip: segment.last_clip,
        })
    })
}
/// Runs one segmented job. The cancellation registration and all callback-owned
/// workspaces must outlive this call and every child started by its callbacks.
pub(crate) fn run(
    application: &Path,
    request: &Request,
    deadline: Instant,
    cancellation: &Cancellation,
    stages: &mut dyn Stages,
) -> Result<(), String> {
    if !request.config.segmented || request.duration <= 0 || request.segment_duration <= 0 {
        return Err("invalid segmented video request".into());
    }
    let lease = CheckpointLease::acquire(Path::new(&request.config.path))?;
    let original_clips = configuration(request, stages)?;
    let alternate = if original_clips.is_none() {
        let mut retained = Vec::new();
        let selected = crate::media::video::cache::alternate::select(
            request,
            &stages.independent_identity()?,
            &mut retained,
        )
        .map_err(|error| {
            if retained.is_empty() {
                error
            } else {
                format!(
                    "{error}; video caches retained at {}",
                    retained
                        .iter()
                        .map(|path| path.display().to_string())
                        .collect::<Vec<_>>()
                        .join(", ")
                )
            }
        })?;
        for path in retained {
            stages.retained_cache(&path)?;
        }
        Some(selected)
    } else {
        None
    };
    let (request, clip_dir, _lease) = if let Some(clips) = original_clips {
        (request, clips, lease)
    } else {
        let selected = alternate
            .as_ref()
            .ok_or("independent video cache is unavailable")?;
        stages.independent_cache(
            Path::new(&request.config.path),
            Path::new(&selected.config.path),
        )?;
        drop(lease);
        let selected_lease = CheckpointLease::acquire(Path::new(&selected.config.path))?;
        let clips = configuration(selected, stages)?.ok_or(
            "independent video checkpoint does not match selected settings; all caches retained",
        )?;
        if clips != Path::new(&selected.config.clips_path) {
            return Err("independent video checkpoint has an unexpected clip directory; all caches retained".into());
        }
        (selected, clips, selected_lease)
    };
    let plan_request = SegmentRequest {
        path: request.config.path.clone(),
        duration: request.duration,
        segment_duration: request.segment_duration,
    };
    loop {
        if cancellation.is_cancelled() {
            return Err("video scaling cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("video scaling deadline exceeded".into());
        }
        let plan = orchestration::next(&plan_request)?;
        let stage = plan["stage"]
            .as_str()
            .ok_or("missing video segment stage")?;
        let start = plan["start_time"]
            .as_i64()
            .and_then(|n| i32::try_from(n).ok())
            .ok_or("invalid segment start")?;
        let length = plan["duration"]
            .as_i64()
            .and_then(|n| i32::try_from(n).ok())
            .ok_or("invalid segment duration")?;
        let last = plan["last_clip"]
            .as_i64()
            .and_then(|n| i32::try_from(n).ok())
            .ok_or("invalid segment clip")?;
        let completed = clips(&clip_dir, last)?;
        if stage == "finished" {
            stages.assemble_final(&completed)?;
            if cancellation.is_cancelled() {
                return Err("video scaling cancelled".into());
            }
            return Ok(());
        }
        let segment = Segment {
            start,
            duration: length,
            last_clip: last,
            clips: clip_dir.clone(),
        };
        if stage == "extract" {
            stages.extract(&segment, &request.split_frames)?;
            frames(&request.split_frames, Some(&request.scaled_frames), false)?;
            persist(cancellation, &request.config.path, &segment, false)?;
        }
        let mut fresh_frames = None;
        if stage == "extract" || stage == "scale" || stage == "assemble" {
            let recovering = stage == "scale";
            let inspecting_cache = stage != "extract";
            let scanned = if stage == "assemble" {
                frames(&request.scaled_frames, None, false)
            } else {
                frames(
                    &request.split_frames,
                    Some(&request.scaled_frames),
                    recovering,
                )
            };
            let (mut names, mut uncertain) = match scanned {
                Ok(names) => (names, None),
                Err(error) if inspecting_cache => (Vec::new(), Some(error)),
                Err(error) => return Err(error),
            };
            if recovering && uncertain.is_none() {
                match fs::symlink_metadata(&request.scaled_frames) {
                    Ok(metadata) if metadata.is_dir() => {
                        match frames(&request.scaled_frames, None, true) {
                            Ok(scaled) => {
                                if scaled.iter().any(|name| names.binary_search(name).is_ok()) {
                                    uncertain = Some("duplicate cached video frame names".into());
                                }
                                names.extend(scaled);
                            }
                            Err(error) => uncertain = Some(error),
                        }
                    }
                    Ok(_) => uncertain = Some("scaled video cache is not a directory".into()),
                    Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
                    Err(error) => uncertain = Some(format!("scaled video cache: {error}")),
                }
                names.sort();
                names.dedup();
            }
            if names.is_empty() && uncertain.is_none() {
                uncertain = Some("video frame cache is empty".into());
            }
            let mut source_size = None;
            if inspecting_cache && uncertain.is_none() {
                match stages.recovery_evidence(
                    &segment,
                    &request.split_frames,
                    &request.scaled_frames,
                    &names,
                )? {
                    RecoveryEvidence::Proven(width, height) => source_size = Some((width, height)),
                    RecoveryEvidence::Unproven(reason) => uncertain = Some(reason),
                }
            }
            if let Some(reason) = uncertain {
                let engine = stages.extract_fresh(&segment, &reason)?;
                fresh_workspace(&engine, request, &clip_dir)?;
                let fresh = frames(&engine.input, None, false)?;
                if engine.expected_frames != fresh.len() || engine.engine != request.config.engine {
                    return Err("fresh video scaling request does not match checkpoint".into());
                }
                let callbacks = RefCell::new(&mut *stages);
                let result = scale::run(
                    application,
                    &engine,
                    deadline,
                    cancellation,
                    &mut |pass| callbacks.borrow_mut().select_device(pass),
                    &mut |pass, passes, attempt, source, output, complete| {
                        callbacks
                            .borrow_mut()
                            .progress(pass, passes, attempt, source, output, complete)
                    },
                )?;
                fresh_frames = Some(result.frames);
            } else if stage == "assemble" {
                frames(&request.scaled_frames, None, false)?;
            } else {
                let engine = stages.prepare_scale(
                    &segment,
                    &request.split_frames,
                    recovering.then_some(request.scaled_frames.as_path()),
                    &names,
                )?;
                if engine.expected_frames != names.len() || engine.engine != request.config.engine {
                    return Err("video scaling request does not match checkpoint".into());
                }
                if frames(&engine.input, None, false)? != names {
                    return Err("staged video frames do not match the cached frame names".into());
                }
                if recovering {
                    for name in &names {
                        let original = request.split_frames.join(name);
                        let cached = if original.is_file() {
                            original
                        } else {
                            request.scaled_frames.join(name)
                        };
                        if !same_file_bytes(&cached, &engine.input.join(name))? {
                            return Err(
                                "staged recovery frame differs from cache; existing cache retained"
                                    .into(),
                            );
                        }
                    }
                }
                let callbacks = RefCell::new(&mut *stages);
                let mut select = |pass| callbacks.borrow_mut().select_device(pass);
                let mut progress =
                    |pass, passes, attempt, source: &Path, output: &Path, complete| {
                        callbacks
                            .borrow_mut()
                            .progress(pass, passes, attempt, source, output, complete)
                    };
                let result = if let Some(source_size) = source_size {
                    crate::media::video::segment::recovery::reconstruct(
                        &crate::media::video::segment::recovery::Scope {
                            application,
                            deadline,
                            cancellation,
                        },
                        &engine,
                        &names,
                        source_size,
                        &mut select,
                        &mut progress,
                    )?
                } else {
                    scale::run(
                        application,
                        &engine,
                        deadline,
                        cancellation,
                        &mut select,
                        &mut progress,
                    )?
                };
                callbacks
                    .borrow_mut()
                    .publish_frames(&segment, &result, &request.scaled_frames)?;
                if frames(&request.scaled_frames, None, false)? != names {
                    return Err("published video frame names differ from extracted frames".into());
                }
                for name in &names {
                    if dimensions(&result.frames.join(name))?
                        != dimensions(&request.scaled_frames.join(name))?
                    {
                        return Err(
                            "published video frame dimensions differ from engine output".into()
                        );
                    }
                }
                persist(cancellation, &request.config.path, &segment, true)?;
            }
        }
        let assembly_frames = fresh_frames.as_deref().unwrap_or(&request.scaled_frames);
        frames(assembly_frames, None, false)?;
        let number = last.checked_add(1).ok_or("video clip number overflow")?;
        let clip = clip_dir.join(format!("{number}.mp4"));
        stages.assemble_clip(&segment, assembly_frames, &clip)?;
        clips(&clip_dir, number)?;
        cancellation.run_if_active(|| {
            progress::advance(&SegmentAdvance {
                path: request.config.path.clone(),
                start_time: start,
                segment_duration: length,
                video_clip: number,
            })
            .map(|_| ())
        })?;
    }
}
