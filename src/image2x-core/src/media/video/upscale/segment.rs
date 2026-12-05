//! Owned segmented video coordination. Legacy caches are never modified.
use std::collections::HashSet;
use std::ffi::OsString;
use std::fs::{self, OpenOptions};
use std::path::{Path, PathBuf};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::segment::scale::{self, RecoveryEvidence, Segment, Stages};
use crate::media::video::upscale::job::{path, Request};
use serde_json::{json, Value};
mod helpers;
use self::helpers::{copy_new, reserve_dir};

struct Adapter<'a> {
    application: &'a Path,
    interpolation_state: &'a std::sync::atomic::AtomicBool,
    job: &'a Request,
    id: &'a str,
    cache: &'a Path,
    root: PathBuf,
    work: &'a Path,
    deadline: Instant,
    cancel: &'a Cancellation,
    fps: String,
    digits: u32,
    interpolation_digits: Option<u32>,
    audio: Option<String>,
    audio_warning: String,
    width: u32,
    height: u32,
    requested: u32,
    custom: Option<(u32, u32)>,
    progress: &'a crate::media::video::job_progress::Lease,
    video_duration: u32,
    frame_count: usize,
    retained: Vec<String>,
    created: HashSet<PathBuf>,
    owned_history: HashSet<PathBuf>,
    alternate_lease: Option<crate::media::video::cache::cleanup::Lease>,
    legacy_pending: bool,
    source_digest: Option<&'a str>,
    source_identity: &'a str,
    media_source: &'a str,
    snapshot: &'a Path,
    outcome: Option<Value>,
}

impl Adapter<'_> {
    fn engine(
        &mut self,
        input: &Path,
        scaled: Option<&Path>,
        names: &[OsString],
    ) -> Result<crate::media::video::scale::EngineRequest, String> {
        let root = reserve_dir(self.work, "segment-engine")?;
        let staged = root.join("frames");
        fs::create_dir(&staged).map_err(|e| format!("video frame staging: {e}"))?;
        for name in names {
            if self.cancel.is_cancelled() {
                return Err("video processing cancelled".into());
            }
            let source = input.join(name);
            let source = if source.is_file() {
                source
            } else {
                scaled.ok_or("missing cached scaled frame")?.join(name)
            };
            copy_new(&source, &staged.join(name))?;
        }
        let devices: Vec<_> = self
            .job
            .devices
            .iter()
            .map(|gpu| crate::media::video::scale::VideoGpu {
                id: gpu.id.clone(),
                tile: gpu.tile,
            })
            .collect();
        let threads = if devices.is_empty()
            || matches!(self.job.engine.as_str(), "waifu2x-converter" | "anime4k")
        {
            format!("{0}:{0}:{0}", self.job.threads)
        } else {
            crate::media::video::scale::multi_gpu(&devices, self.job.threads)?.1
        };
        self.frame_count = names.len();
        Ok(crate::media::video::scale::EngineRequest {
            id: self.id.into(),
            engine: self.job.engine.clone(),
            input: staged,
            workspace: root,
            expected_frames: names.len(),
            scale: self.requested,
            denoise: self.job.denoise,
            model: self.job.model.clone(),
            tta: self.job.tta,
            always_use_2x: false,
            threads: Some(threads),
            retry_count: self.job.retry_count,
            force_retry_count: 0,
            caffe: self.job.caffe.clone(),
            converter: self.job.converter.clone(),
            converter_devices: if matches!(
                self.job.engine.as_str(),
                "waifu2x-converter" | "anime4k"
            ) {
                devices
            } else {
                Vec::new()
            },
            anime: self.job.anime.clone(),
        })
    }
}

impl Stages for Adapter<'_> {
    fn validate_resume(
        &mut self,
        config: &crate::state::settings::qt_ini::IniMap,
    ) -> Result<bool, String> {
        if self.legacy_pending {
            return Ok(false);
        }
        let expected = path(&self.root.join("clips"))?;
        let start = match config.get("Progress/StartTime") {
            None => 0,
            Some(crate::state::settings::qt_ini::IniValue::String(value)) => {
                match value.parse::<u32>() {
                    Ok(value) if value <= self.video_duration => value,
                    _ => return Ok(false),
                }
            }
            _ => return Ok(false),
        };
        if let Some(value) = config.get("Progress/OLDSegmentDuration") {
            let length = match value {
                crate::state::settings::qt_ini::IniValue::String(value) => {
                    match value.parse::<i32>() {
                        Ok(value) => value,
                        Err(_) => return Ok(false),
                    }
                }
                _ => return Ok(false),
            };
            if length > 0 && length as u32 > self.video_duration - start {
                return Ok(false);
            }
        }
        match config.get("VideoConfiguration/VideoClipsFolderPath") {
            Some(crate::state::settings::qt_ini::IniValue::String(value)) if *value == expected => {
                Ok(true)
            }
            _ => Ok(false),
        }
    }

    fn independent_identity(&mut self) -> Result<String, String> {
        let source =
            fs::canonicalize(&self.job.source).map_err(|e| format!("video source: {e}"))?;
        let metadata = fs::metadata(&source).map_err(|e| format!("video source: {e}"))?;
        let modified = metadata
            .modified()
            .map_err(|e| format!("video source timestamp: {e}"))?
            .duration_since(std::time::UNIX_EPOCH)
            .map_err(|e| format!("video source timestamp: {e}"))?
            .as_nanos();
        Ok(json!({"source": path(&source)?, "source_sha256": self.source_digest,
            "size": metadata.len(), "modified_ns": modified.to_string(),
            "source_identity": self.source_identity, "settings": crate::media::video::upscale::job::cache_settings(self.job)?}).to_string())
    }

    fn independent_cache(&mut self, original: &Path, checkpoint: &Path) -> Result<(), String> {
        self.retained.push(path(original)?);
        self.root = checkpoint
            .parent()
            .ok_or("independent video cache parent is missing")?
            .to_path_buf();
        self.alternate_lease = Some(crate::media::video::cache::cleanup::Lease::acquire(
            &self.root,
        )?);
        self.legacy_pending = false;
        let clips = self.root.join("clips");
        match fs::create_dir(&clips) {
            Ok(()) => {}
            Err(e)
                if e.kind() == std::io::ErrorKind::AlreadyExists
                    && fs::symlink_metadata(&clips).is_ok_and(|m| m.file_type().is_dir()) => {}
            Err(e) => return Err(format!("independent video clip cache: {e}")),
        }
        Ok(())
    }

    fn retained_cache(&mut self, retained: &Path) -> Result<(), String> {
        self.retained.push(path(retained)?);
        Ok(())
    }

    fn extract(&mut self, segment: &Segment, output: &Path) -> Result<(), String> {
        let prepared = self.prepare(segment)?;
        self.record_warning(&prepared);
        let frames = PathBuf::from(
            prepared["prepared"]["frame_directory"]
                .as_str()
                .ok_or("video frames unavailable")?,
        );
        let frames = self.interpolate_before(&frames)?;
        self.preserve(output)?;
        fs::create_dir(output).map_err(|e| format!("reserve segment frames: {e}"))?;
        self.created.insert(output.to_path_buf());
        for entry in fs::read_dir(frames).map_err(|e| format!("video frames: {e}"))? {
            let entry = entry.map_err(|e| format!("video frames: {e}"))?;
            copy_new(&entry.path(), &output.join(entry.file_name()))?;
        }
        Ok(())
    }

    fn prepare_scale(
        &mut self,
        _: &Segment,
        input: &Path,
        scaled: Option<&Path>,
        names: &[OsString],
    ) -> Result<crate::media::video::scale::EngineRequest, String> {
        self.engine(input, scaled, names)
    }

    fn recovery_evidence(
        &mut self,
        segment: &Segment,
        _: &Path,
        scaled: &Path,
        names: &[OsString],
    ) -> Result<RecoveryEvidence, String> {
        if matches!(self.job.engine.as_str(), "waifu2x-converter" | "anime4k")
            && self.requested == 1
        {
            return Ok(RecoveryEvidence::Unproven(
                "scale-one processed frames cannot be distinguished by dimensions".into(),
            ));
        }
        if names.iter().all(|name| scaled.join(name).is_file()) {
            let identity = self.independent_identity()?;
            if crate::media::video::segment::evidence::check(
                &crate::media::video::segment::evidence::Snapshot {
                    root: &self.root,
                    start: segment.start,
                    duration: segment.duration,
                    identity: &identity,
                    width: self.width,
                    height: self.height,
                },
                scaled,
                names,
                self.cancel,
            )? {
                return Ok(RecoveryEvidence::Proven(self.width, self.height));
            }
        }
        Ok(RecoveryEvidence::Unproven(
            "cached frame provenance is not independently verifiable".into(),
        ))
    }

    fn extract_fresh(
        &mut self,
        segment: &Segment,
        _: &str,
    ) -> Result<crate::media::video::scale::EngineRequest, String> {
        let prepared = self.prepare(segment)?;
        self.record_warning(&prepared);
        let input = PathBuf::from(
            prepared["prepared"]["frame_directory"]
                .as_str()
                .ok_or("video frames unavailable")?,
        );
        let input = self.interpolate_before(&input)?;
        let mut names = fs::read_dir(&input)
            .map_err(|e| format!("video frames: {e}"))?
            .map(|entry| entry.map(|entry| entry.file_name()))
            .collect::<Result<Vec<_>, _>>()
            .map_err(|e| format!("video frames: {e}"))?;
        names.sort();
        self.engine(&input, None, &names)
    }

    fn select_device(&mut self, _: usize) -> Result<crate::media::video::scale::Device, String> {
        if self.cancel.is_cancelled() {
            return Err("video processing cancelled".into());
        }
        let devices: Vec<_> = self
            .job
            .devices
            .iter()
            .map(|v| crate::media::video::scale::VideoGpu {
                id: v.id.clone(),
                tile: v.tile,
            })
            .collect();
        if devices.is_empty() || matches!(self.job.engine.as_str(), "waifu2x-converter" | "anime4k")
        {
            Ok(crate::media::video::scale::Device {
                gpu: self.job.gpu.clone(),
                tile: Some(self.job.tile.to_string()),
            })
        } else {
            Ok(crate::media::video::scale::multi_gpu(&devices, self.job.threads)?.0)
        }
    }

    fn progress(
        &mut self,
        pass: usize,
        passes: usize,
        attempt: u64,
        _: &Path,
        output: &Path,
        complete: bool,
    ) -> Result<(), String> {
        self.progress.scale_pass(
            pass,
            passes,
            attempt,
            output,
            self.frame_count as u64,
            complete,
        )
    }

    fn publish_frames(
        &mut self,
        segment: &Segment,
        result: &crate::media::video::scale::EngineResult,
        output: &Path,
    ) -> Result<(), String> {
        self.preserve(output)?;
        fs::create_dir(output).map_err(|e| format!("reserve scaled video frames: {e}"))?;
        self.created.insert(output.to_path_buf());
        for entry in
            fs::read_dir(&result.frames).map_err(|e| format!("scaled video frames: {e}"))?
        {
            let entry = entry.map_err(|e| format!("scaled video frames: {e}"))?;
            copy_new(&entry.path(), &output.join(entry.file_name()))?;
        }
        let identity = self.independent_identity()?;
        crate::media::video::segment::evidence::write(
            &crate::media::video::segment::evidence::Snapshot {
                root: &self.root,
                start: segment.start,
                duration: segment.duration,
                identity: &identity,
                width: self.width,
                height: self.height,
            },
            output,
            self.cancel,
        )?;
        Ok(())
    }

    fn assemble_clip(
        &mut self,
        segment: &Segment,
        frames: &Path,
        clip: &Path,
    ) -> Result<(), String> {
        let (frames, digits) = self.interpolate_for_clip(frames)?;
        self.interpolation_digits = None;
        let frames = frames.as_path();
        let options = self.options(frames)?;
        let start = u32::try_from(segment.start).map_err(|_| "invalid segment start")?;
        let duration = u32::try_from(segment.duration).map_err(|_| "invalid segment duration")?;
        self.progress
            .segment(start, duration, self.video_duration, false)?;
        let parent = clip.parent().ok_or("video clip directory is missing")?;
        let staging_dir = reserve_dir(parent, ".image2x-clip")?;
        let staging = staging_dir.join("clip.mp4");
        crate::media::video::media::run_scoped(
            &crate::media::video::media::VideoMediaRequest::AssembleFrames {
                frame_directory: path(frames)?,
                output_path: path(&staging)?,
                audio_path: None,
                denoise_level: None,
                fps: self.output_fps()?,
                digits,
                options,
                timeout_ms: self.job.timeout_ms,
            },
            self.deadline,
            self.cancel,
        )
        .map_err(|error| {
            format!(
                "{error}; video clip staging retained at {}",
                staging_dir.display()
            )
        })?;
        self.preserve(clip)?;
        self.cancel.run_if_active(|| {
            fs::hard_link(&staging, clip).map_err(|e| format!("publish video clip: {e}"))
        })?;
        self.created.insert(clip.to_path_buf());
        fs::remove_file(&staging)
            .map_err(|e| format!("video clip staging retained at {}: {e}", staging.display()))?;
        fs::remove_dir(&staging_dir).map_err(|e| {
            format!(
                "video clip staging retained at {}: {e}",
                staging_dir.display()
            )
        })?;
        self.progress
            .segment(start, duration, self.video_duration, true)?;
        Ok(())
    }

    fn assemble_final(&mut self, clips: &[PathBuf]) -> Result<(), String> {
        self.progress.stage("verifying_source")?;
        if !crate::media::video::cache::source_digest::matches(
            Path::new(&self.job.source),
            self.snapshot,
            self.deadline,
            self.cancel,
        )? {
            return Err("video source changed during processing".into());
        }
        self.progress.stage("assembling")?;
        let label = self
            .custom
            .map(|(w, h)| format!("{w}x{h}"))
            .unwrap_or_else(|| format!("{}x", self.job.scale));
        let assembly = crate::media::video::output::assembly::Assembly {
            source: self.job.source.clone(),
            source_snapshot: Some(path(self.snapshot)?),
            dimensions: label,
            denoise: Some(self.job.denoise),
            input: crate::media::video::output::assembly::Input::Clips {
                clips: clips.iter().map(|p| path(p)).collect::<Result<_, _>>()?,
            },
            audio_path: self.audio.clone(),
            denoise_level: self.job.denoise_level,
            options: self.final_options(clips)?,
            timeout_ms: self.job.timeout_ms,
            keep_cache: self.job.keep_cache,
            delete_original: self.job.delete_original,
            replace_original: self.job.replace_original,
            trash_original: self.job.trash_original,
            trash_replaced: self.job.trash_replaced,
            output_directory: self.job.output_directory.clone(),
            keep_name: self.job.keep_name,
            keep_parent: self.job.keep_parent,
            overwrite: self.job.overwrite,
        };
        self.outcome = Some(crate::media::video::output::assembly::run_scoped(
            self.id,
            &assembly,
            self.deadline,
            self.cancel,
        )?);
        Ok(())
    }
}

/// Borrowed job inputs for one owned segmented run. Everything is owned by the
/// caller's job and workspace and must outlive the run.
pub(crate) struct Context<'a> {
    pub application: &'a Path,
    pub id: &'a str,
    pub job: &'a Request,
    pub preparation: &'a Value,
    pub cache: &'a Path,
    pub work: &'a Path,
    pub width: u32,
    pub height: u32,
    pub requested: u32,
    pub custom: Option<(u32, u32)>,
    pub deadline: Instant,
    pub cancel: &'a Cancellation,
    pub progress: &'a crate::media::video::job_progress::Lease,
    pub source_digest: Option<&'a str>,
    pub source_identity: &'a str,
    pub media_source: &'a str,
    pub snapshot: &'a Path,
    pub interpolation_state: &'a std::sync::atomic::AtomicBool,
}

/// Coordinate segment checkpoints, private staging and final durable output.
pub(crate) fn run(context: Context<'_>) -> Result<Value, String> {
    let Context {
        application,
        id,
        job,
        preparation,
        cache,
        work,
        width,
        height,
        requested,
        custom,
        deadline,
        cancel,
        progress,
        source_digest,
        source_identity,
        media_source,
        snapshot,
        interpolation_state,
    } = context;
    let root = cache.join("segments");
    let identity = crate::media::video::upscale::job::cache_settings(job)?.to_string();
    match fs::create_dir(&root) {
        Ok(()) => {
            use std::io::Write;
            let mut owner = OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(root.join(".owner"))
                .map_err(|e| format!("video segment ownership: {e}"))?;
            owner
                .write_all(identity.as_bytes())
                .and_then(|()| owner.sync_all())
                .map_err(|e| format!("video segment ownership: {e}"))?;
        }
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
            if !fs::symlink_metadata(&root)
                .map_err(|e| format!("video segment cache: {e}"))?
                .file_type()
                .is_dir()
                || !fs::symlink_metadata(root.join(".owner"))
                    .map_err(|e| format!("video segment ownership: {e}"))?
                    .file_type()
                    .is_file()
                || fs::read(root.join(".owner"))
                    .map_err(|e| format!("video segment ownership: {e}"))?
                    .as_slice()
                    != identity.as_bytes()
            {
                return Err("video segment cache ownership is unconfirmed".into());
            }
        }
        Err(e) => return Err(format!("reserve video segment cache: {e}")),
    }
    let clips = root.join("clips");
    match fs::create_dir(&clips) {
        Ok(()) => {}
        Err(e)
            if e.kind() == std::io::ErrorKind::AlreadyExists
                && fs::symlink_metadata(&clips).is_ok_and(|m| m.file_type().is_dir()) => {}
        Err(e) => return Err(format!("video clip cache: {e}")),
    }
    let legacy = PathBuf::from(
        preparation["names"]["config"]
            .as_str()
            .ok_or("video configuration path unavailable")?,
    );
    let legacy_exists = fs::symlink_metadata(&legacy).is_ok();
    let using_legacy = fs::symlink_metadata(&legacy)
        .is_ok_and(|metadata| metadata.file_type().is_file())
        && fs::read(&legacy)
            .ok()
            .and_then(|data| crate::state::settings::qt_ini::parse(&data, true).ok())
            .is_some_and(|map| {
                let text = |key: &str| match map.get(key) {
                    Some(crate::state::settings::qt_ini::IniValue::String(value)) => {
                        Some(value.as_str())
                    }
                    _ => None,
                };
                let boolean =
                    |key: &str| matches!(text(key), Some("true" | "false" | "1" | "0" | ""));
                [
                    "VideoConfiguration/DenoiseLevel",
                    "VideoConfiguration/ScaleRatio",
                    "VideoConfiguration/CustRes_height",
                    "VideoConfiguration/CustRes_width",
                    "VideoConfiguration/MultipleOfFPS",
                ]
                .iter()
                .all(|key| text(key).is_some_and(|value| value.parse::<i32>().is_ok()))
                    && [
                        "VideoConfiguration/CustRes_isEnabled",
                        "VideoConfiguration/isProcessBySegment",
                        "VideoConfiguration/isVideoFrameInterpolationEnabled",
                    ]
                    .iter()
                    .all(|key| boolean(key))
                    && text("VideoConfiguration/EngineName").is_some_and(|value| !value.is_empty())
                    && text("VideoConfiguration/VideoClipsFolderPath")
                        .is_some_and(|value| !value.is_empty())
            });
    let checkpoint = if using_legacy {
        legacy.clone()
    } else {
        root.join("video.ini")
    };
    let split = if using_legacy {
        PathBuf::from(
            preparation["names"]["split"]
                .as_str()
                .ok_or("legacy frame path unavailable")?,
        )
    } else {
        root.join("frames")
    };
    let scaled = if using_legacy {
        PathBuf::from(
            preparation["names"]["scaled"]
                .as_str()
                .ok_or("legacy scaled frame path unavailable")?,
        )
    } else {
        split.join("scaled")
    };
    let duration = preparation["duration_seconds"]
        .as_i64()
        .and_then(|v| i32::try_from(v).ok())
        .filter(|v| *v > 0)
        .ok_or("video duration unavailable")?;
    let segment_duration = job
        .segment_duration
        .and_then(|v| i32::try_from(v).ok())
        .filter(|v| *v > 0)
        .ok_or("invalid segment duration")?;
    let config = crate::media::video::segment::progress::VideoConfig {
        path: path(&checkpoint)?,
        scale_ratio: (job.scale as i32).max(1),
        denoise_level: job.denoise,
        custom_enabled: custom.is_some(),
        custom_height: custom
            .map(|v| i32::try_from(v.1).map_err(|_| "video height too large"))
            .transpose()?
            .unwrap_or(0),
        custom_width: custom
            .map(|v| i32::try_from(v.0).map_err(|_| "video width too large"))
            .transpose()?
            .unwrap_or(0),
        engine: job.engine.clone(),
        segmented: true,
        clips_path: path(&clips)?,
        clips_name: "clips".into(),
        interpolation: job.interpolation.is_some(),
        fps_multiple: job
            .interpolation
            .as_ref()
            .map(|s| {
                i32::try_from(s.fps_multiple).map_err(|_| "interpolation multiplier is too large")
            })
            .transpose()?
            .unwrap_or(0),
    };
    let prepared = &preparation["prepared"];
    let mut stages = Adapter {
        application,
        interpolation_state,
        job,
        id,
        cache,
        root,
        work,
        deadline,
        cancel,
        fps: prepared["fps"]
            .as_str()
            .ok_or("video frame rate unavailable")?
            .to_owned(),
        digits: prepared["digits"]
            .as_u64()
            .and_then(|v| u32::try_from(v).ok())
            .ok_or("video frame digits unavailable")?,
        interpolation_digits: None,
        audio: prepared["audio_path"].as_str().map(str::to_owned),
        audio_warning: prepared["audio_warning"].as_str().unwrap_or("").to_owned(),
        width,
        height,
        requested,
        custom,
        progress,
        video_duration: u32::try_from(duration).map_err(|_| "invalid video duration")?,
        frame_count: 0,
        retained: Vec::new(),
        created: HashSet::new(),
        owned_history: HashSet::new(),
        alternate_lease: None,
        legacy_pending: using_legacy,
        source_digest,
        source_identity,
        media_source,
        snapshot,
        outcome: None,
    };
    if legacy_exists {
        stages.retained.push(path(&legacy)?);
        for key in ["split", "scaled"] {
            if let Some(value) = preparation["names"][key].as_str() {
                if fs::symlink_metadata(value).is_ok() {
                    stages.retained.push(value.to_owned());
                }
            }
        }
    }
    let request = scale::Request {
        config,
        duration,
        segment_duration,
        split_frames: split,
        scaled_frames: scaled,
    };
    if let Err(error) = scale::run(application, &request, deadline, cancel, &mut stages) {
        if error.contains("cleanup unconfirmed") {
            if let Some(lease) = &stages.alternate_lease {
                lease.retain_lock();
            }
        }
        let warning = if stages.audio_warning.is_empty() {
            String::new()
        } else {
            format!("; {}", stages.audio_warning)
        };
        let retained = if stages.retained.is_empty() {
            String::new()
        } else {
            format!("; video caches retained at {}", stages.retained.join(", "))
        };
        let release = stages
            .alternate_lease
            .as_ref()
            .and_then(|lease| lease.release().err())
            .map_or(String::new(), |error| format!("; {error}"));
        return Err(format!("{error}{warning}{retained}{release}"));
    }
    let mut outcome = stages
        .outcome
        .take()
        .ok_or("video final outcome unavailable")?;
    let mut warnings = Vec::new();
    if !stages.audio_warning.is_empty() {
        warnings.push(stages.audio_warning.clone());
    }
    if let Some(warning) = outcome["warning"].as_str().filter(|v| !v.is_empty()) {
        warnings.push(warning.to_owned());
    }
    if let Some(lease) = &stages.alternate_lease {
        if job.keep_cache {
            stages.retained.push(path(&stages.root)?);
        } else if let Err(error) = lease.cleanup(&stages.owned_history, false) {
            warnings.push(error);
            stages.retained.push(path(&stages.root)?);
            if source_digest.is_none() {
                outcome["preserve_parent_cache"] = json!(true);
            }
        }
        if let Err(error) = lease.release() {
            warnings.push(error);
        }
    }
    if !stages.retained.is_empty() {
        warnings.push(format!(
            "Video caches retained at {}",
            stages.retained.join(", ")
        ));
    }
    if !warnings.is_empty() {
        outcome["warning"] = json!(warnings.join("\n"));
    }
    outcome["owned_history"] = json!(stages
        .owned_history
        .iter()
        .map(|p| p.to_string_lossy())
        .collect::<Vec<_>>());
    Ok(outcome)
}
