//! Whole-job coordination for packaged NCNN video upscalers.

use std::path::Path;
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

use crate::frame_cancel::Cancellation;
use crate::protocol::{GifEngineSettings, GifFinish};

#[derive(Debug, Deserialize)]
pub(crate) struct OutputSettings {
    pub enabled: bool,
    pub video_encoder: Vec<String>,
    pub audio_encoder: Vec<String>,
    pub audio_bitrate_kbps: u32,
    pub pixel_format: Vec<String>,
    pub extra_options: Vec<String>,
}

#[derive(Deserialize)]
pub(crate) struct Request {
    pub input_path: String,
    pub engine: String,
    pub settings: GifEngineSettings,
    pub requested_scale: f64,
    pub custom_width: Option<u32>,
    pub custom_height: Option<u32>,
    pub aspect: String,
    pub denoise: i32,
    pub retry_count: u32,
    pub timeout_ms: u64,
    pub bitrate_kbps: i32,
    pub options: Vec<String>,
    #[serde(default)]
    pub output_settings: Option<OutputSettings>,
    pub audio_denoise: Option<f64>,
    pub keep_cache: bool,
    pub finish: GifFinish,
    pub conversion: crate::video_prepare_media::Conversion,
    pub segment_enabled: bool,
    pub segment_duration: i32,
    #[serde(default)]
    pub gpu_devices: Option<Vec<crate::video_scale::VideoGpu>>,
    #[serde(default)]
    pub gpu_threads: Option<u32>,
}

// Keep existing cache identities stable when equivalent typed options replace argv.
impl std::fmt::Debug for Request {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Request")
            .field("input_path", &self.input_path)
            .field("engine", &self.engine)
            .field("settings", &self.settings)
            .field("requested_scale", &self.requested_scale)
            .field("custom_width", &self.custom_width)
            .field("custom_height", &self.custom_height)
            .field("aspect", &self.aspect)
            .field("denoise", &self.denoise)
            .field("retry_count", &self.retry_count)
            .field("timeout_ms", &self.timeout_ms)
            .field("bitrate_kbps", &self.bitrate_kbps)
            .field("options", &self.output_options(true))
            .field("audio_denoise", &self.audio_denoise)
            .field("keep_cache", &self.keep_cache)
            .field("finish", &self.finish)
            .field("conversion", &self.conversion)
            .field("segment_enabled", &self.segment_enabled)
            .field("segment_duration", &self.segment_duration)
            .field("gpu_devices", &self.gpu_devices)
            .field("gpu_threads", &self.gpu_threads)
            .finish()
    }
}

impl Request {
    pub(crate) fn output_options(&self, audio_available: bool) -> Vec<String> {
        let Some(settings) = &self.output_settings else {
            return self.options.clone();
        };
        let mut options = Vec::new();
        if settings.enabled {
            if !settings.video_encoder.is_empty() {
                options.push("-c:v".into());
                options.extend(settings.video_encoder.iter().cloned());
            }
            if audio_available && !settings.audio_encoder.is_empty() {
                options.push("-c:a".into());
                options.extend(settings.audio_encoder.iter().cloned());
            }
            if audio_available && settings.audio_bitrate_kbps > 0 {
                options.extend(["-b:a".into(), format!("{}k", settings.audio_bitrate_kbps)]);
            }
        }
        options.push("-pix_fmt".into());
        if settings.enabled && !settings.pixel_format.is_empty() {
            options.extend(settings.pixel_format.iter().cloned());
        } else {
            options.push("yuv420p".into());
        }
        if settings.enabled { options.extend(settings.extra_options.iter().cloned()); }
        options.extend(self.options.iter().cloned());
        options
    }
}

fn text(path: &Path) -> Result<String, String> {
    path.to_str().map(str::to_owned).ok_or_else(|| "video path is not UTF-8".into())
}

fn positive(value: &Value, name: &str) -> Result<u32, String> {
    value.as_u64().and_then(|n| u32::try_from(n).ok()).filter(|n| *n > 0)
        .ok_or_else(|| format!("video {name} is unavailable"))
}

fn checked_rate(rate: &str) -> bool {
    rate.split_once('/').is_some_and(|(a, b)| {
        a.parse::<u64>().is_ok_and(|n| n > 0) && b.parse::<u64>().is_ok_and(|n| n > 0)
    })
}

struct OwnedContext<'a> {
    application: &'a Path,
    id: &'a str,
    request: &'a Request,
    source: &'a Path,
    work: &'a Path,
    cancel: &'a Cancellation,
    gpu: Option<&'a crate::srmd_gpu::Lease>,
    progress: &'a crate::video_job_progress::Lease,
    group: Option<&'a (crate::video_scale::Device, String)>,
    source_stamp: crate::video_real_identity::SourceStamp,
    source_snapshot: &'a Path,
    deadline: Instant,
}

struct VideoGeometry<'a> {
    width: u32,
    height: u32,
    fps: &'a str,
    requested: u32,
    target: Option<(u32, u32)>,
    artifacts: &'a Value,
}

struct JobScope<'a> {
    application: &'a Path,
    id: &'a str,
    request: &'a Request,
    source: &'a Path,
    source_stamp: crate::video_real_identity::SourceStamp,
    cancel: &'a Cancellation,
    gpu: Option<&'a crate::srmd_gpu::Lease>,
    progress: &'a crate::video_job_progress::Lease,
    group: Option<&'a (crate::video_scale::Device, String)>,
    deadline: Instant,
}

/// The cancellation registration and GPU lease outlive preparation, every
/// engine child, assembly and the atomic publication decision.
pub(crate) fn run(application: &Path, id: &str, request: &Request) -> Result<Value, String> {
    if !matches!(request.engine.as_str(), "realcugan-ncnn-vulkan" | "realesrgan-ncnn-vulkan" | "realsr-ncnn-vulkan")
        || request.timeout_ms == 0
        || !request.requested_scale.is_finite() || !(0.0..=1024.0).contains(&request.requested_scale)
        || request.requested_scale == 0.0
        || request.segment_duration <= 0
        || !matches!(request.aspect.as_str(), "ignore" | "fit" | "expand")
        || !matches!((request.custom_width, request.custom_height), (None, None) | (Some(1..), Some(1..)))
        || request.custom_width.is_some_and(|n| n > i32::MAX as u32)
        || request.custom_height.is_some_and(|n| n > i32::MAX as u32)
    {
        return Err("invalid video job settings".into());
    }
    let deadline = Instant::now().checked_add(Duration::from_millis(request.timeout_ms))
        .ok_or("video timeout is too large")?;
    let cancel = Cancellation::register(id)?;
    let progress = crate::video_job_progress::Lease::register(id)?;
    let group = request.gpu_devices.as_ref().map(|devices| {
        let threads = request.gpu_threads.ok_or("missing video GPU thread count")?;
        crate::video_scale::multi_gpu(devices, threads)
    }).transpose()?;
    let gpu = if request.settings.gpu_on_demand && group.is_none() {
        Some(crate::srmd_gpu::Lease::register(id)?)
    } else { None };
    let source = crate::video_media::canonical_file(&request.input_path)?;
    let source_stamp = crate::video_real_identity::stamp(&source)?;
    progress.stage("fingerprinting")?;
    let source_digest = crate::video_real_identity::digest(&source, deadline, &cancel)?;
    if crate::video_real_identity::stamp(&source)? != source_stamp {
        return Err("video source changed while establishing its identity".into());
    }
    let scope = JobScope { application, id, request, source: &source, source_stamp, cancel: &cancel,
        gpu: gpu.as_ref(), progress: &progress, group: group.as_ref(), deadline };
    run_attempt(&scope, source_digest.as_deref())
}

fn run_attempt(scope: &JobScope<'_>, source_digest: Option<&str>) -> Result<Value, String> {
    let JobScope { application, id, request, source, source_stamp, cancel, gpu, progress, group, deadline } = *scope;
    let work = crate::gif_media::workspace()?;
    progress.stage("snapshotting")?;
    let source_snapshot = crate::video_real_identity::snapshot(source, &work, source_stamp, deadline, cancel)
        .map_err(|error| format!("{error}; video workspace retained at {}", work.display()))?;
    let cache_identity = source_digest.map_or_else(|| format!("fresh:{}", work.display()),
        |digest| format!("sha256:{digest}"));
    let cache_key = format!("{cache_identity};{request:?}");
    let mut preparation = crate::video_prepare::Request {
        input_path: text(&source_snapshot)?, segment_enabled: request.segment_enabled, segment_duration: request.segment_duration,
        timeout_ms: request.timeout_ms,
        // Legacy checkpoints have no content fingerprint and cannot prove they
        // belong to the current source, even when size and timestamps match.
        settings: None,
        media: None,
        progress: true,
    };
    let plan = match crate::video_prepare::run_scoped_with_source(&preparation, source, source_digest.is_some(), deadline, cancel, progress) {
        Ok(value) => value,
        Err(error) => return Err(format!("{error}; video workspace retained at {}", work.display())),
    };
    let segmented = plan["segmented"].as_bool().ok_or("video segment decision unavailable")?;
    preparation.media = Some(crate::video_prepare_media::MediaSettings {
            workspace: text(&work.join("prepared"))?, cache_key: cache_key.clone(),
            conversion: crate::video_prepare_media::Conversion {
                enabled: request.conversion.enabled,
                ignore_frame_rate_mode: request.conversion.ignore_frame_rate_mode,
                video_copy: request.conversion.video_copy, audio_copy: request.conversion.audio_copy,
                video_bitrate_kbps: request.conversion.video_bitrate_kbps,
                audio_bitrate_kbps: request.conversion.audio_bitrate_kbps,
                extra_options: request.conversion.extra_options.clone(),
            }, start_seconds: if segmented { Some(0) } else { None },
            duration_seconds: if segmented { Some(1) } else { None },
        });
    let prepared = match crate::video_prepare::run_scoped_with_source(&preparation, source, source_digest.is_some(), deadline, cancel, progress) {
        Ok(value) => value,
        Err(error) => return Err(format!("{error}; video workspace retained at {}", work.display())),
    };
    let artifacts = &prepared["prepared"];
    let result = (|| -> Result<Value, String> {
    let metadata = &prepared["metadata"];
    let width = positive(&metadata["width"], "width")?;
    let height = positive(&metadata["height"], "height")?;
    let fps = artifacts["fps"].as_str().filter(|s| checked_rate(s))
        .ok_or("video frame rate is unavailable")?.to_owned();
    let target = match (request.custom_width, request.custom_height) {
        (Some(w), Some(h)) => Some((w, h)),
        (None, None) if request.requested_scale.fract() != 0.0 => {
            let w = (f64::from(width) * request.requested_scale).round();
            let h = (f64::from(height) * request.requested_scale).round();
            if w < 1.0 || h < 1.0 || w > f64::from(u32::MAX) || h > f64::from(u32::MAX) {
                return Err("invalid video dimensions".into());
            }
            let w = w as u32;
            let h = h as u32;
            Some((w.checked_add(w % 2).ok_or("video width overflow")?,
                  h.checked_add(h % 2).ok_or("video height overflow")?))
        }
        _ => None,
    };
    let requested = match target {
        Some((w, h)) => w.div_ceil(width).max(h.div_ceil(height)).max(1),
        None => request.requested_scale as u32,
    };
    if segmented {
        crate::video_real_segment::run(crate::video_real_segment::Job {
            application, id, request, source: &source, work: &work,
            cancellation: cancel, gpu, group, progress, source_digest, source_stamp, source_snapshot: &source_snapshot,
            cache_identity: &cache_identity, deadline, prepared: &prepared,
            width, height, fps: &fps, requested_scale: requested, target,
        }, &plan)
    } else {
        run_owned(OwnedContext { application, id, request, source: &source,
            work: &work, cancel, gpu, group, progress, source_stamp, source_snapshot: &source_snapshot, deadline },
            VideoGeometry { width, height, fps: &fps, requested, target, artifacts })
    }
    })();
    match result {
        Ok(mut value) => {
            let completed = matches!(value["status"].as_str(), Some("Finished" | "Finished, original file deleted"));
            let warning = artifacts["audio_warning"].as_str().unwrap_or("").to_ascii_lowercase();
            let recovery_retained = artifacts["recovered"].as_array().is_none_or(|items| !items.is_empty())
                || warning.contains("recovery") || warning.contains("retained");
            if recovery_retained {
                value["recovery_workspace"] = json!(text(&work)?);
            }
            let fresh_cache_retained = source_digest.is_none() && segmented && value["cache_path"].as_str().is_some();
            if fresh_cache_retained { value["recovery_workspace"] = json!(text(&work)?); }
            if !request.keep_cache && completed && !recovery_retained && !fresh_cache_retained {
                match crate::video_real_cleanup::cleanup(&work, &source_snapshot, source,
                    &cache_key, source_digest.is_some()) {
                    Ok(true) => {}
                    Ok(false) => value["recovery_workspace"] = json!(text(&work)?),
                    Err(error) => {
                        value["recovery_workspace"] = json!(text(&work)?);
                        let previous = value["warning"].as_str().unwrap_or("");
                        let warning = format!("Video workspace cleanup failed; inspect {}: {error}", work.display());
                        value["warning"] = json!(if previous.is_empty() {
                            warning
                        } else {
                            format!("{previous}\n{warning}")
                        });
                    }
                }
            } else if value["cache_path"].as_str().is_none() {
                value["cache_path"] = json!(text(&work)?);
            }
            Ok(value)
        }
        Err(error) => {
            let warning = artifacts["audio_warning"].as_str().unwrap_or("");
            Err(format!("{error}; {warning}; video workspace retained at {}", work.display()))
        }
    }
}

fn run_owned(context: OwnedContext<'_>, geometry: VideoGeometry<'_>) -> Result<Value, String> {
    let OwnedContext { application, id, request, source, work, cancel, gpu, progress, group, source_stamp, source_snapshot, deadline } = context;
    let VideoGeometry { width, height, fps, requested, target, artifacts } = geometry;
    let input = std::path::PathBuf::from(artifacts["frame_directory"].as_str()
        .ok_or("prepared video frames are unavailable")?);
    let count = artifacts["frame_count"].as_u64().and_then(|n| usize::try_from(n).ok())
        .ok_or("prepared video frame count is unavailable")?;
    if count == 0 { return Err("video contains no extracted frames".into()); }
    let engine = crate::video_scale::EngineRequest {
        id: id.into(), engine: request.engine.clone(), input, workspace: work.to_path_buf(),
        expected_frames: count, scale: requested, denoise: request.denoise,
        model: request.settings.model.clone(), tta: request.settings.tta,
        always_use_2x: request.settings.always_use_2x,
        threads: Some(group.map_or_else(|| request.settings.threads.clone(), |(_, threads)| threads.clone())),
        retry_count: request.retry_count,
        force_retry_count: 0,
    };
    let result = crate::video_scale::run(application, &engine, deadline, cancel,
        &mut |pass| {
            if let Some((device, _)) = group {
                Ok(crate::video_scale::Device { gpu: device.gpu.clone(), tile: device.tile.clone() })
            } else if let Some(gpu) = gpu {
                let millis = u64::try_from(deadline.saturating_duration_since(Instant::now()).as_millis())
                    .unwrap_or(u64::MAX).min(60_000);
                let (gpu, tile) = gpu.request(pass, cancel, millis)?;
                Ok(crate::video_scale::Device { gpu: Some(gpu), tile: Some(tile) })
            } else {
                Ok(crate::video_scale::Device { gpu: request.settings.gpu.clone(),
                    tile: Some(request.settings.tile.to_string()) })
            }
        }, &mut |pass, passes, attempt, _, output, completed|
            progress.scale_pass(pass, passes, attempt, output, count as u64, completed))?;
    let (target_width, target_height) = target.unwrap_or((
        width.checked_mul(requested).ok_or("video width overflow")?,
        height.checked_mul(requested).ok_or("video height overflow")?,
    ));
    let output = crate::video_policy::run(&crate::video_policy::VideoPolicy::Output {
        width: i32::try_from(width.checked_mul(result.scale).ok_or("video width overflow")?).map_err(|_| "video width overflow")?,
        height: i32::try_from(height.checked_mul(result.scale).ok_or("video height overflow")?).map_err(|_| "video height overflow")?,
        fps: fps.into(), interpolation_multiple: None, bitrate_kbps: request.bitrate_kbps,
        custom_resolution: target.is_some(), custom_width: i32::try_from(target_width).map_err(|_| "video width overflow")?,
        custom_height: i32::try_from(target_height).map_err(|_| "video height overflow")?,
        overscaled: result.scale != requested, source_width: i32::try_from(width).map_err(|_| "video width overflow")?,
        source_height: i32::try_from(height).map_err(|_| "video height overflow")?,
        scale: i32::try_from(requested).map_err(|_| "invalid video scale")?, aspect: request.aspect.clone(),
    })?;
    let mut options = output["options"].as_array().ok_or("video output options unavailable")?
        .iter().map(|v| v.as_str().map(str::to_owned).ok_or("invalid video output option"))
        .collect::<Result<Vec<_>, _>>()?;
    options.extend(request.output_options(artifacts["audio_path"].as_str().is_some()));
    let dimensions = target.map_or_else(|| format!("{}x", request.requested_scale),
        |(w, h)| format!("{w}x{h}"));
    let audio = artifacts["audio_path"].as_str().map(str::to_owned);
    let finish = &request.finish;
    let assembly = crate::video_assembly::Assembly {
        source: text(source)?, source_snapshot: Some(text(source_snapshot)?), dimensions,
        denoise: if request.engine == "realsr-ncnn-vulkan" { None } else { Some(request.denoise) },
        input: crate::video_assembly::Input::Frames { frame_directory: text(&result.frames)?, fps: fps.into(),
            digits: artifacts["digits"].as_u64().and_then(|n| u32::try_from(n).ok()).ok_or("video frame digits unavailable")? },
        audio_path: audio, denoise_level: request.audio_denoise, options,
        timeout_ms: request.timeout_ms, keep_cache: request.keep_cache,
        delete_original: finish.delete_original, replace_original: finish.replace_original,
        trash_original: finish.trash_original, trash_replaced: finish.trash_replaced,
        output_directory: finish.output_directory.clone(), keep_name: finish.keep_name,
        keep_parent: finish.keep_parent, overwrite: finish.overwrite,
    };
    progress.stage("fingerprinting")?;
    crate::video_real_identity::unchanged(source, source_snapshot, source_stamp, deadline, cancel)?;
    progress.stage("assembling")?;
    let mut outcome = crate::video_assembly::run_scoped(id, &assembly, deadline, cancel)?;
    outcome["actual_scale"] = json!(result.scale);
    outcome["audio_warning"] = artifacts["audio_warning"].clone();
    Ok(outcome)
}
