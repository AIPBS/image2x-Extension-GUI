//! Segmented Real-engine video stages with private legacy-cache recovery.
use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::media::VideoMediaRequest;
use crate::media::video::real::job::Request;
use crate::media::video::real::workspace::copy::copy_frames;
use crate::media::video::segment::scale::{RecoveryEvidence, Segment, Stages};
use serde_json::Value;
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::Instant;
mod files;
mod legacy;
use self::files::{names, text};
pub(crate) struct Job<'a> {
    pub application: &'a Path,
    pub id: &'a str,
    pub request: &'a Request,
    pub source: &'a Path,
    pub work: &'a Path,
    pub cancellation: &'a Cancellation,
    pub gpu: Option<&'a crate::engines::still::srmd::gpu::Lease>,
    pub group: Option<&'a (crate::media::video::scale::Device, String)>,
    pub progress: &'a crate::media::video::job_progress::Lease,
    pub source_digest: Option<&'a str>,
    pub cache_identity: &'a str,
    pub source_snapshot: &'a Path,
    pub source_stamp: crate::media::video::real::identity::SourceStamp,
    pub deadline: Instant,
    pub prepared: &'a Value,
    pub width: u32,
    pub height: u32,
    pub fps: &'a str,
    pub requested_scale: u32,
    pub target: Option<(u32, u32)>,
    pub interpolation_state: &'a std::sync::atomic::AtomicBool,
}
struct VideoStages<'a> {
    job: Job<'a>,
    input: String,
    audio: Option<String>,
    digits: u32,
    output_digits: u32,
    checkpoint: PathBuf,
    video_duration: u32,
    actual_scale: u32,
    outcome: Option<Value>,
    legacy_unproven: Option<String>,
    recovery_notice: Option<String>,
    retain_recovery: bool,
}
impl VideoStages<'_> {
    fn media(&self, request: VideoMediaRequest) -> Result<Value, String> {
        crate::media::video::media::run_scoped(&request, self.job.deadline, self.job.cancellation)
    }
    fn options(&self, actual: u32, audio_available: bool) -> Result<Vec<String>, String> {
        let request = self.job.request;
        let (width, height) = self.job.target.unwrap_or((
            self.job
                .width
                .checked_mul(self.job.requested_scale)
                .ok_or("video width overflow")?,
            self.job
                .height
                .checked_mul(self.job.requested_scale)
                .ok_or("video height overflow")?,
        ));
        let plan =
            crate::media::video::policy::run(&crate::media::video::policy::VideoPolicy::Output {
                width: i32::try_from(
                    self.job
                        .width
                        .checked_mul(actual)
                        .ok_or("video width overflow")?,
                )
                .map_err(|_| "video width overflow")?,
                height: i32::try_from(
                    self.job
                        .height
                        .checked_mul(actual)
                        .ok_or("video height overflow")?,
                )
                .map_err(|_| "video height overflow")?,
                fps: self.job.fps.into(),
                interpolation_multiple: request.interpolation.as_ref().map(|s| s.fps_multiple),
                bitrate_kbps: request.bitrate_kbps,
                custom_resolution: self.job.target.is_some(),
                custom_width: i32::try_from(width).map_err(|_| "video width overflow")?,
                custom_height: i32::try_from(height).map_err(|_| "video height overflow")?,
                overscaled: actual != self.job.requested_scale,
                source_width: i32::try_from(self.job.width).map_err(|_| "video width overflow")?,
                source_height: i32::try_from(self.job.height)
                    .map_err(|_| "video height overflow")?,
                scale: i32::try_from(self.job.requested_scale)
                    .map_err(|_| "video scale overflow")?,
                aspect: request.aspect.clone(),
            })?;
        let mut options = plan["options"]
            .as_array()
            .ok_or("video options unavailable")?
            .iter()
            .map(|v| v.as_str().map(str::to_owned).ok_or("invalid video option"))
            .collect::<Result<Vec<_>, _>>()?;
        options.extend(request.output_options(audio_available));
        Ok(options)
    }
}
impl Stages for VideoStages<'_> {
    fn validate_resume(
        &mut self,
        _config: &crate::state::settings::qt_ini::IniMap,
    ) -> Result<bool, String> {
        Ok(true)
    }
    fn independent_identity(&mut self) -> Result<String, String> {
        crate::media::video::real::identity::cache_identity(&self.job)
    }
    fn independent_cache(&mut self, original: &Path, checkpoint: &Path) -> Result<(), String> {
        let notice = format!(
            "Existing video cache retained at {}; new checkpoint at {}",
            original.display(),
            checkpoint.display()
        );
        self.recovery_notice = Some(match self.recovery_notice.take() {
            Some(previous) => format!("{previous}\n{notice}"),
            None => notice,
        });
        Ok(())
    }
    fn retained_cache(&mut self, retained: &Path) -> Result<(), String> {
        let notice = format!(
            "Incompatible video cache retained at {}",
            retained.display()
        );
        self.recovery_notice = Some(match self.recovery_notice.take() {
            Some(previous) => format!("{previous}\n{notice}"),
            None => notice,
        });
        Ok(())
    }
    fn extract(&mut self, segment: &Segment, output: &Path) -> Result<(), String> {
        crate::media::video::real::identity::check_stamp(
            self.job.source,
            self.job.source_stamp,
            self.job.cancellation,
        )?;
        self.job.progress.segment_context(
            segment.start as u32,
            segment.duration as u32,
            self.video_duration,
        )?;
        self.job.progress.segment(
            segment.start as u32,
            segment.duration as u32,
            self.video_duration,
            false,
        )?;
        if let Some(path) = crate::media::video::real::workspace::reserve::prepare_frames(
            output,
            self.job.cancellation,
        )? {
            self.record_retained(&path);
        }
        let before = self
            .job
            .request
            .interpolation
            .as_ref()
            .filter(|s| !s.after_scale);
        let extracted = if before.is_some() {
            let path = self
                .job
                .work
                .join(format!("interpolation-source-{}", segment.start));
            fs::create_dir(&path).map_err(|e| format!("reserve interpolation source: {e}"))?;
            path
        } else {
            output.to_path_buf()
        };
        self.media(VideoMediaRequest::ExtractFrames {
            input_path: self.input.clone(),
            output_directory: text(&extracted)?,
            fps: self.job.fps.into(),
            digits: self.digits,
            start_seconds: Some(segment.start as u32),
            duration_seconds: Some(segment.duration as u32),
            timeout_ms: self.job.request.timeout_ms,
        })?;
        if let Some(settings) = before {
            let result = crate::media::video::real::job::interpolate(
                crate::media::video::real::job::Interpolation {
                    application: self.job.application,
                    settings,
                    input: &extracted,
                    workspace: &self
                        .job
                        .work
                        .join(format!("interpolation-before-{}", segment.start)),
                    deadline: self.job.deadline,
                    cancel: self.job.cancellation,
                    progress: self.job.progress,
                    state: self.job.interpolation_state,
                },
            )
            .map_err(|error| match error {
                crate::engines::frame::workflow::Error::Engine(error)
                | crate::engines::frame::workflow::Error::Fatal(error) => error,
            })?;
            self.output_digits = result.digits;
            let frames = names(&result.frames)?;
            if frames.len() != result.frame_count as usize {
                return Err("interpolation frame count does not match output".into());
            }
            copy_frames(
                &result.frames,
                output,
                &frames,
                self.job.cancellation,
                self.job.deadline,
            )?;
        }
        crate::media::video::real::identity::check_stamp(
            self.job.source,
            self.job.source_stamp,
            self.job.cancellation,
        )
    }
    fn prepare_scale(
        &mut self,
        segment: &Segment,
        input: &Path,
        scaled_cache: Option<&Path>,
        frame_names: &[OsString],
    ) -> Result<crate::media::video::scale::EngineRequest, String> {
        self.job.progress.segment_context(
            segment.start as u32,
            segment.duration as u32,
            self.video_duration,
        )?;
        let root = self
            .job
            .work
            .join(format!("engine-segment-{}", segment.start));
        fs::create_dir(&root).map_err(|e| format!("reserve video engine workspace: {e}"))?;
        let staged = root.join("input");
        fs::create_dir(&staged).map_err(|e| format!("reserve video engine frames: {e}"))?;
        for name in frame_names {
            let original = input.join(name);
            let source = if original.is_file() {
                input
            } else {
                scaled_cache.ok_or("missing video recovery cache")?
            };
            copy_frames(
                source,
                &staged,
                std::slice::from_ref(name),
                self.job.cancellation,
                self.job.deadline,
            )?;
        }
        Ok(crate::media::video::scale::EngineRequest {
            id: self.job.id.into(),
            engine: self.job.request.engine.clone(),
            input: staged,
            workspace: root,
            expected_frames: frame_names.len(),
            scale: self.job.requested_scale,
            denoise: self.job.request.denoise,
            model: self.job.request.settings.model.clone(),
            tta: self.job.request.settings.tta,
            always_use_2x: self.job.request.settings.always_use_2x,
            threads: Some(self.job.group.map_or_else(
                || self.job.request.settings.threads.clone(),
                |(_, threads)| threads.clone(),
            )),
            retry_count: self.job.request.retry_count,
            force_retry_count: 0,
            caffe: None,
            converter: None,
            converter_devices: Vec::new(),
            anime: None,
        })
    }
    fn recovery_evidence(
        &mut self,
        segment: &Segment,
        input: &Path,
        scaled: &Path,
        expected: &[OsString],
    ) -> Result<RecoveryEvidence, String> {
        crate::media::video::real::identity::check_stamp(
            self.job.source,
            self.job.source_stamp,
            self.job.cancellation,
        )?;
        self.job.progress.segment_context(
            segment.start as u32,
            segment.duration as u32,
            self.video_duration,
        )?;
        if self
            .job
            .request
            .interpolation
            .as_ref()
            .is_some_and(|s| !s.after_scale)
        {
            return Ok(RecoveryEvidence::Unproven(
                "interpolated frames require fresh extraction".into(),
            ));
        }
        if let Some(reason) = self.legacy_unproven.take() {
            return Ok(RecoveryEvidence::Unproven(reason));
        }
        let evidence = crate::media::video::real::workspace::evidence::inspect(
            &crate::media::video::real::workspace::evidence::Context {
                input: &self.input,
                source: self.job.source,
                workspace: self.job.work,
                checkpoint: &self.checkpoint,
                fps: self.job.fps,
                digits: self.digits,
                timeout_ms: self.job.request.timeout_ms,
                duration: self.video_duration as i32,
                segment_duration: self.job.request.segment_duration,
                width: self.job.width,
                height: self.job.height,
                deadline: self.job.deadline,
                cancel: self.job.cancellation,
            },
            segment,
            input,
            scaled,
            expected,
        )?;
        crate::media::video::real::identity::check_stamp(
            self.job.source,
            self.job.source_stamp,
            self.job.cancellation,
        )?;
        Ok(evidence)
    }
    fn extract_fresh(
        &mut self,
        segment: &Segment,
        _reason: &str,
    ) -> Result<crate::media::video::scale::EngineRequest, String> {
        crate::media::video::real::identity::check_stamp(
            self.job.source,
            self.job.source_stamp,
            self.job.cancellation,
        )?;
        self.job.progress.segment_context(
            segment.start as u32,
            segment.duration as u32,
            self.video_duration,
        )?;
        self.retain_recovery = true;
        self.legacy_unproven = None;
        let fresh = self.job.work.join(format!("fresh-{}", segment.start));
        fs::create_dir(&fresh).map_err(|e| format!("fresh video frames: {e}"))?;
        let before = self
            .job
            .request
            .interpolation
            .as_ref()
            .filter(|s| !s.after_scale);
        let extracted = if before.is_some() {
            let path = self
                .job
                .work
                .join(format!("fresh-source-{}", segment.start));
            fs::create_dir(&path).map_err(|e| format!("reserve interpolation source: {e}"))?;
            path
        } else {
            fresh.clone()
        };
        self.media(VideoMediaRequest::ExtractFrames {
            input_path: self.input.clone(),
            output_directory: text(&extracted)?,
            fps: self.job.fps.into(),
            digits: self.digits,
            start_seconds: Some(segment.start as u32),
            duration_seconds: Some(segment.duration as u32),
            timeout_ms: self.job.request.timeout_ms,
        })?;
        if let Some(settings) = before {
            let result = crate::media::video::real::job::interpolate(
                crate::media::video::real::job::Interpolation {
                    application: self.job.application,
                    settings,
                    input: &extracted,
                    workspace: &self
                        .job
                        .work
                        .join(format!("fresh-interpolation-{}", segment.start)),
                    deadline: self.job.deadline,
                    cancel: self.job.cancellation,
                    progress: self.job.progress,
                    state: self.job.interpolation_state,
                },
            )
            .map_err(|error| match error {
                crate::engines::frame::workflow::Error::Engine(error)
                | crate::engines::frame::workflow::Error::Fatal(error) => error,
            })?;
            self.output_digits = result.digits;
            let frames = names(&result.frames)?;
            if frames.len() != result.frame_count as usize {
                return Err("interpolation frame count does not match output".into());
            }
            copy_frames(
                &result.frames,
                &fresh,
                &frames,
                self.job.cancellation,
                self.job.deadline,
            )?;
        }
        crate::media::video::real::identity::check_stamp(
            self.job.source,
            self.job.source_stamp,
            self.job.cancellation,
        )?;
        let extracted = names(&fresh)?;
        if extracted.is_empty() {
            return Err("video segment has no extracted frames".into());
        }
        self.prepare_scale(segment, &fresh, None, &extracted)
    }
    fn select_device(&mut self, pass: usize) -> Result<crate::media::video::scale::Device, String> {
        if let Some((device, _)) = self.job.group {
            Ok(crate::media::video::scale::Device {
                gpu: device.gpu.clone(),
                tile: device.tile.clone(),
            })
        } else if let Some(lease) = self.job.gpu {
            let timeout = u64::try_from(
                self.job
                    .deadline
                    .saturating_duration_since(Instant::now())
                    .as_millis(),
            )
            .unwrap_or(u64::MAX)
            .min(60_000);
            let (gpu, tile) = lease.request(pass, self.job.cancellation, timeout)?;
            Ok(crate::media::video::scale::Device {
                gpu: Some(gpu),
                tile: Some(tile),
            })
        } else {
            Ok(crate::media::video::scale::Device {
                gpu: self.job.request.settings.gpu.clone(),
                tile: Some(self.job.request.settings.tile.to_string()),
            })
        }
    }
    fn progress(
        &mut self,
        pass: usize,
        passes: usize,
        attempt: u64,
        source: &Path,
        output: &Path,
        complete: bool,
    ) -> Result<(), String> {
        self.job.progress.scale_pass(
            pass,
            passes,
            attempt,
            output,
            names(source)?.len() as u64,
            complete,
        )
    }
    fn publish_frames(
        &mut self,
        _segment: &Segment,
        result: &crate::media::video::scale::EngineResult,
        output: &Path,
    ) -> Result<(), String> {
        crate::media::video::real::identity::check_stamp(
            self.job.source,
            self.job.source_stamp,
            self.job.cancellation,
        )?;
        self.actual_scale = result.scale;
        if output.exists() {
            let parent = output
                .parent()
                .and_then(Path::parent)
                .ok_or("video cache parent missing")?;
            // Stop and this short recovery rename are mutually exclusive.
            let retained = self.job.cancellation.run_if_active(|| {
                crate::media::video::real::workspace::reserve::retain_directory(output, parent)
            })?;
            self.record_retained(&retained);
        }
        let entries = names(&result.frames)?;
        copy_frames(
            &result.frames,
            output,
            &entries,
            self.job.cancellation,
            self.job.deadline,
        )?;
        Ok(())
    }
    fn assemble_clip(
        &mut self,
        segment: &Segment,
        frames: &Path,
        clip: &Path,
    ) -> Result<(), String> {
        self.actual_scale = crate::media::video::real::workspace::clip::frame_scale(
            frames,
            self.job.width,
            self.job.height,
        )?;
        let interpolated = if let Some(settings) = self
            .job
            .request
            .interpolation
            .as_ref()
            .filter(|s| s.after_scale)
        {
            Some(
                crate::media::video::real::job::interpolate(
                    crate::media::video::real::job::Interpolation {
                        application: self.job.application,
                        settings,
                        input: frames,
                        workspace: &self
                            .job
                            .work
                            .join(format!("interpolation-after-{}", segment.start)),
                        deadline: self.job.deadline,
                        cancel: self.job.cancellation,
                        progress: self.job.progress,
                        state: self.job.interpolation_state,
                    },
                )
                .map_err(|error| match error {
                    crate::engines::frame::workflow::Error::Engine(error)
                    | crate::engines::frame::workflow::Error::Fatal(error) => error,
                })?,
            )
        } else {
            None
        };
        let warning = crate::media::video::real::workspace::clip::assemble(
            crate::media::video::real::workspace::clip::Clip {
                job: &self.job,
                segment,
                frames: interpolated.as_ref().map_or(frames, |o| o.frames.as_path()),
                output: clip,
                digits: interpolated
                    .as_ref()
                    .map_or(self.output_digits, |o| o.digits),
                video_duration: self.video_duration,
                options: self.options(self.actual_scale, false)?,
            },
        )?;
        if let Some(warning) = warning {
            self.recovery_notice = Some(match self.recovery_notice.take() {
                Some(previous) => format!("{previous}\n{warning}"),
                None => warning,
            });
        }
        Ok(())
    }
    fn assemble_final(&mut self, clips: &[PathBuf]) -> Result<(), String> {
        self.job.progress.stage("fingerprinting")?;
        crate::media::video::real::identity::unchanged(
            self.job.source,
            self.job.source_snapshot,
            self.job.source_stamp,
            self.job.deadline,
            self.job.cancellation,
        )?;
        let request = self.job.request;
        let dimensions = self.job.target.map_or_else(
            || format!("{}x", request.requested_scale),
            |(w, h)| format!("{w}x{h}"),
        );
        let finish = &request.finish;
        let assembly = crate::media::video::output::assembly::Assembly {
            source: text(self.job.source)?,
            source_snapshot: Some(text(self.job.source_snapshot)?),
            dimensions,
            denoise: if request.engine == "realsr-ncnn-vulkan" {
                None
            } else {
                Some(request.denoise)
            },
            input: crate::media::video::output::assembly::Input::Clips {
                clips: clips
                    .iter()
                    .map(|p| text(p))
                    .collect::<Result<Vec<_>, _>>()?,
            },
            audio_path: self.audio.clone(),
            denoise_level: request.audio_denoise,
            options: self.options(self.actual_scale, self.audio.is_some())?,
            timeout_ms: request.timeout_ms,
            keep_cache: request.keep_cache,
            delete_original: finish.delete_original,
            replace_original: finish.replace_original,
            trash_original: finish.trash_original,
            trash_replaced: finish.trash_replaced,
            output_directory: finish.output_directory.clone(),
            keep_name: finish.keep_name,
            keep_parent: finish.keep_parent,
            overwrite: finish.overwrite,
        };
        self.job.progress.stage("assembling")?;
        self.outcome = Some(crate::media::video::output::assembly::run_scoped(
            self.job.id,
            &assembly,
            self.job.deadline,
            self.job.cancellation,
        )?);
        Ok(())
    }
}
/// Copy compatible legacy state into an owned workspace before advancing it.
pub(crate) fn run(job: Job<'_>, plan: &Value) -> Result<Value, String> {
    let mut retained = Vec::new();
    run_inner(job, plan, &mut retained).map_err(|error| {
        let paths = retained
            .iter()
            .map(|path| path.display().to_string())
            .filter(|path| !error.contains(path.as_str()))
            .collect::<Vec<_>>();
        if paths.is_empty() {
            error
        } else {
            format!("{error}; video caches retained at {}", paths.join(", "))
        }
    })
}

fn run_inner(job: Job<'_>, plan: &Value, retained: &mut Vec<PathBuf>) -> Result<Value, String> {
    let artifacts = &job.prepared["prepared"];
    let input = artifacts["input_path"]
        .as_str()
        .ok_or("prepared video is unavailable")?
        .to_owned();
    let metadata = crate::media::video::media::run_scoped(
        &VideoMediaRequest::Probe {
            input_path: input.clone(),
            timeout_ms: job.request.timeout_ms,
        },
        job.deadline,
        job.cancellation,
    )?;
    let frames = metadata["frame_count"]
        .as_str()
        .and_then(|value| value.parse::<u128>().ok())
        .filter(|count| *count > 0)
        .ok_or("prepared video frame count is unavailable")?;
    let (numerator, denominator) = job.fps.split_once('/').ok_or("invalid video frame rate")?;
    let numerator = numerator
        .parse::<u128>()
        .map_err(|_| "invalid video frame rate")?;
    let denominator = denominator
        .parse::<u128>()
        .map_err(|_| "invalid video frame rate")?;
    if numerator == 0 || denominator == 0 {
        return Err("invalid video frame rate".into());
    }
    let duration = frames
        .checked_mul(denominator)
        .ok_or("video duration overflow")?
        .div_ceil(numerator);
    let duration = i32::try_from(duration).map_err(|_| "video duration is too large")?;
    if duration <= 0 {
        return Err("video duration is unavailable for segmentation".into());
    }
    let digits = artifacts["digits"]
        .as_u64()
        .and_then(|n| u32::try_from(n).ok())
        .ok_or("video frame digits are unavailable")?;
    let audio = artifacts["audio_path"].as_str().map(str::to_owned);
    let old_config = Path::new(
        plan["names"]["config"]
            .as_str()
            .ok_or("legacy video configuration missing")?,
    );
    let target = job.target;
    let original_settings = crate::media::video::segment::progress::VideoConfig {
        path: text(old_config)?,
        scale_ratio: i32::try_from(job.requested_scale).map_err(|_| "invalid video scale")?,
        denoise_level: job.request.denoise,
        custom_enabled: target.is_some(),
        custom_width: target.map_or(0, |(w, _)| w as i32),
        custom_height: target.map_or(0, |(_, h)| h as i32),
        engine: job.request.engine.clone(),
        segmented: true,
        clips_path: String::new(),
        clips_name: "clips".into(),
        interpolation: job.request.interpolation.is_some(),
        fps_multiple: job
            .request
            .interpolation
            .as_ref()
            .map(|s| {
                i32::try_from(s.fps_multiple)
                    .map_err(|_| "invalid interpolation frame rate multiple")
            })
            .transpose()?
            .unwrap_or(0),
    };
    let original = crate::media::video::segment::scale::Request {
        config: original_settings,
        duration,
        segment_duration: job.request.segment_duration,
        split_frames: PathBuf::from(
            plan["names"]["split"]
                .as_str()
                .ok_or("legacy video frames missing")?,
        ),
        scaled_frames: PathBuf::from(
            plan["names"]["scaled"]
                .as_str()
                .ok_or("legacy scaled frames missing")?,
        ),
    };
    let segment_request = crate::media::video::cache::alternate::select(
        &original,
        &crate::media::video::real::identity::cache_identity(&job)?,
        retained,
    )?;
    let config = PathBuf::from(&segment_request.config.path);
    let mut reservation = crate::media::video::real::workspace::reserve::Lease::acquire(&config)?;
    let split = segment_request.split_frames.clone();
    let scaled = segment_request.scaled_frames.clone();
    let clips = PathBuf::from(&segment_request.config.clips_path);
    let existing = config.exists();
    if !existing {
        fs::create_dir(&split).map_err(|e| format!("reserve video segment frames: {e}"))?;
        fs::create_dir(&clips).map_err(|e| format!("reserve video segment clips: {e}"))?;
        crate::media::video::segment::progress::initialize(&segment_request.config)?;
    }
    let legacy_unproven =
        legacy::recover(&job, plan, old_config, &config, &split, &scaled, existing)?;
    let application = job.application;
    let deadline = job.deadline;
    let cancellation = job.cancellation;
    let mut stages = VideoStages {
        actual_scale: job.requested_scale,
        job,
        input,
        audio,
        digits,
        output_digits: digits,
        checkpoint: config.clone(),
        video_duration: duration as u32,
        outcome: None,
        legacy_unproven,
        retain_recovery: false,
        recovery_notice: old_config
            .exists()
            .then(|| format!("Legacy video cache retained at {}", old_config.display())),
    };
    for path in retained.iter() {
        stages.retained_cache(path)?;
    }
    if let Err(error) = crate::media::video::segment::scale::run(
        application,
        &segment_request,
        deadline,
        cancellation,
        &mut stages,
    ) {
        let error = match &stages.recovery_notice {
            Some(notice) => format!("{error}; {notice}"),
            None => error,
        };
        return Err(crate::media::video::real::identity::retain_failed(
            error,
            &config,
            old_config,
            stages.job.source,
            stages.job.source_stamp,
            stages.job.source_digest.is_some(),
            &mut reservation,
        ));
    }
    let mut outcome = stages
        .outcome
        .take()
        .ok_or("video segment assembly returned no outcome")?;
    outcome["actual_scale"] = serde_json::json!(stages.actual_scale);
    outcome["audio_warning"] = stages.job.prepared["prepared"]["audio_warning"].clone();
    outcome["recovery_notice"] = serde_json::json!(stages.recovery_notice);
    let cache = config.parent().ok_or("video cache directory missing")?;
    let completed = matches!(
        outcome["status"].as_str(),
        Some("Finished" | "Finished, original file deleted")
    );
    if !completed || stages.job.request.keep_cache || stages.retain_recovery {
        outcome["cache_path"] = serde_json::json!(text(cache)?);
    } else {
        match crate::media::video::real::workspace::reserve::cleanup_owned_cache(cache) {
            Ok(true) => {}
            Ok(false) => outcome["cache_path"] = serde_json::json!(text(cache)?),
            Err(error) => {
                outcome["cache_path"] = serde_json::json!(text(cache)?);
                let previous = outcome["warning"].as_str().unwrap_or("");
                let warning = format!(
                    "Video cache cleanup failed; inspect {}: {error}",
                    cache.display()
                );
                outcome["warning"] = serde_json::json!(if previous.is_empty() {
                    warning
                } else {
                    format!("{previous}\n{warning}")
                });
            }
        }
    }
    Ok(outcome)
}
