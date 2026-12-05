//! Whole-video Waifu2x and SRMD processing under one cancellation identity.
use crate::ipc::cancel::frames::Cancellation;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::cell::Cell;
use std::collections::HashSet;
use std::fs;
use std::fs::OpenOptions;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};
mod helpers;
pub(crate) use helpers::{cache_settings, interpolated_fps};
#[derive(Debug, Deserialize, Serialize)]
pub struct Gpu {
    pub id: String,
    pub tile: u32,
}
#[derive(Debug, Deserialize, Serialize)]
pub struct Request {
    pub source: String,
    pub engine: String,
    pub model: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub caffe: Option<crate::media::animation::engine::CaffeSettings>,
    pub scale: f64,
    pub custom_width: Option<u32>,
    pub custom_height: Option<u32>,
    pub denoise: i32,
    pub tta: bool,
    pub gpu: Option<String>,
    pub tile: u32,
    pub devices: Vec<Gpu>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub converter: Option<crate::engines::still::converter::Settings>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub anime: Option<crate::engines::still::anime4k::image::Settings>,
    pub threads: u32,
    pub retry_count: u32,
    pub timeout_ms: u64,
    pub bitrate_kbps: i32,
    pub aspect: String,
    pub conversion: crate::media::video::prepare::media::Conversion,
    pub output_options: Vec<String>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub audio_output_options: Vec<String>,
    pub denoise_level: Option<f64>,
    pub keep_cache: bool,
    pub delete_original: bool,
    pub replace_original: bool,
    pub trash_original: bool,
    pub trash_replaced: bool,
    pub output_directory: Option<String>,
    pub keep_name: bool,
    pub keep_parent: bool,
    pub overwrite: bool,
    #[serde(default)]
    pub segment_duration: Option<u32>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub interpolation: Option<crate::engines::frame::workflow::Settings>,
    #[serde(default, skip_serializing)]
    pub queue_row: Option<usize>,
}
pub(crate) struct Workspace {
    pub(crate) path: PathBuf,
    pub(crate) retain: Cell<bool>,
}
impl Workspace {
    fn cleanup(&self) -> Result<(), String> {
        // The workspace was reserved exclusively and its children have finished.
        self.retain.set(true);
        fs::remove_dir_all(&self.path)
            .map_err(|e| format!("video workspace retained at {}: {e}", self.path.display()))
    }
}
impl Drop for Workspace {
    fn drop(&mut self) {
        // Every child has been reaped before cleanup; an uncertain child retains the tree.
        if !self.retain.get() {
            let _ = fs::remove_dir_all(&self.path);
        }
    }
}
pub(crate) fn path(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "video path is not UTF-8".into())
}
pub(crate) fn dimension(value: &Value, name: &str) -> Result<u32, String> {
    value[name]
        .as_u64()
        .and_then(|v| u32::try_from(v).ok())
        .filter(|v| *v > 0)
        .ok_or_else(|| format!("video {name} is unavailable"))
}

fn stage_frames(source: &Path, workspace: &Path, cancel: &Cancellation) -> Result<PathBuf, String> {
    let target = workspace.join("frames");
    fs::create_dir(&target).map_err(|e| format!("reserve video frame workspace: {e}"))?;
    for entry in fs::read_dir(source).map_err(|e| format!("prepared video frames: {e}"))? {
        if cancel.is_cancelled() {
            return Err("video processing cancelled".into());
        }
        let entry = entry.map_err(|e| format!("prepared video frame: {e}"))?;
        if !entry
            .file_type()
            .map_err(|e| format!("prepared video frame: {e}"))?
            .is_file()
        {
            return Err("prepared video frame is not a regular file".into());
        }
        let mut input =
            fs::File::open(entry.path()).map_err(|e| format!("prepared video frame: {e}"))?;
        let mut output = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(target.join(entry.file_name()))
            .map_err(|e| format!("reserve staged video frame: {e}"))?;
        std::io::copy(&mut input, &mut output).map_err(|e| format!("stage video frame: {e}"))?;
    }
    Ok(target)
}

fn complete(
    outcome: Result<Value, String>,
    cache: &Path,
    work: &Workspace,
    lease: &crate::media::video::cache::cleanup::Lease,
    keep: bool,
    fresh: bool,
) -> Result<Value, String> {
    match outcome {
        Err(error) => {
            if error.contains("cleanup unconfirmed") {
                lease.retain_lock();
            }
            work.retain.set(true);
            let error = match lease.release() {
                Ok(()) => error,
                Err(release) => format!("{error}; {release}"),
            };
            Err(if work.retain.get() {
                format!(
                    "{error}; video workspace retained at {}; video cache retained at {}",
                    work.path.display(),
                    cache.display()
                )
            } else {
                format!("{error}; video cache retained at {}", cache.display())
            })
        }
        Ok(mut value) => {
            if fresh {
                let warning = value["warning"].as_str().unwrap_or("").to_owned();
                let message =
                    "Source digest unavailable; this job used a fresh, non-reusable snapshot.";
                value["warning"] = json!(if warning.is_empty() {
                    message.to_owned()
                } else {
                    format!("{warning}\n{message}")
                });
            }
            let preserve_parent = value["preserve_parent_cache"].as_bool().unwrap_or(false);
            let history: HashSet<PathBuf> = value["owned_history"]
                .as_array()
                .into_iter()
                .flatten()
                .filter_map(Value::as_str)
                .map(PathBuf::from)
                .collect();
            if let Some(object) = value.as_object_mut() {
                object.remove("owned_history");
                object.remove("preserve_parent_cache");
            }
            if keep || preserve_parent {
                value["cache_path"] = json!(path(cache)?);
                work.retain.set(true);
                let warning = value["warning"].as_str().unwrap_or("").to_owned();
                let retained = format!("Video workspace retained at {}", work.path.display());
                value["warning"] = json!(if warning.is_empty() {
                    retained
                } else {
                    format!("{warning}\n{retained}")
                });
            } else if let Err(error) = lease.cleanup(&history, true) {
                let warning = value["warning"].as_str().unwrap_or("").to_owned();
                value["warning"] = json!(if warning.is_empty() {
                    error
                } else {
                    format!("{warning}\n{error}")
                });
                value["cache_path"] = json!(path(cache)?);
            } else if let Some(object) = value.as_object_mut() {
                object.remove("cache_path");
            }
            if let Err(error) = lease.release() {
                let warning = value["warning"].as_str().unwrap_or("").to_owned();
                value["warning"] = json!(if warning.is_empty() {
                    error
                } else {
                    format!("{warning}\n{error}")
                });
            }
            if !keep && !preserve_parent {
                if let Err(error) = work.cleanup() {
                    let warning = value["warning"].as_str().unwrap_or("").to_owned();
                    value["warning"] = json!(if warning.is_empty() {
                        error
                    } else {
                        format!("{warning}\n{error}")
                    });
                }
            }
            Ok(value)
        }
    }
}
/// Keep registration alive from probing through atomic publication and disposition.
pub(crate) fn run(
    application: &Path,
    id: &str,
    job: &Request,
    notice: std::sync::Arc<std::sync::atomic::AtomicBool>,
) -> Result<Value, String> {
    if !matches!(
        job.engine.as_str(),
        "waifu2x-ncnn-vulkan"
            | "srmd-ncnn-vulkan"
            | "srmd-cuda"
            | "waifu2x-caffe"
            | "waifu2x-converter"
            | "anime4k"
    ) || !job.scale.is_finite()
        || job.scale <= 0.0
        || job.threads == 0
        || job.timeout_ms == 0
    {
        return Err("invalid video upscaling settings".into());
    }
    if job.engine == "waifu2x-converter" && job.converter.is_none() {
        return Err("missing Converter video settings".into());
    }
    if job.engine == "anime4k" && job.anime.is_none() {
        return Err("missing Anime4K video settings".into());
    }
    if job
        .interpolation
        .as_ref()
        .is_some_and(|settings| settings.fps_multiple == 0)
    {
        return Err("invalid interpolation frame rate multiplier".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(job.timeout_ms))
        .ok_or("video timeout is too large")?;
    let cancel = Cancellation::register(id)?;
    let progress = crate::media::video::job_progress::Lease::register_with_notice(id, notice)?;
    let interpolation_state = helpers::interpolation_state(job.queue_row)?;
    progress.stage("identifying_source")?;
    let work = Workspace {
        path: crate::media::gif::media::workspace()?,
        retain: Cell::new(false),
    };
    let source = fs::canonicalize(&job.source).map_err(|e| format!("video source: {e}"))?;
    let digest_before =
        crate::media::video::cache::source_digest::read(&source, deadline, &cancel)?;
    let mut snapshot = work.path.join("source-copy");
    if let Some(extension) = source.extension() {
        snapshot.set_extension(extension);
    }
    crate::media::video::cache::source_digest::snapshot(&source, &snapshot, deadline, &cancel)?;
    if !crate::media::video::cache::source_digest::matches(&source, &snapshot, deadline, &cancel)? {
        return Err("video source changed while it was being copied".into());
    }
    let source_digest = if digest_before.is_some() {
        crate::media::video::cache::source_digest::read(&snapshot, deadline, &cancel)?
    } else {
        None
    };
    if let (Some(before), Some(after)) = (&digest_before, &source_digest) {
        if before != after {
            return Err("video source changed while it was being copied".into());
        }
    }
    let cache_settings = cache_settings(job)?;
    let mut source_identity = if source_digest.is_some() {
        json!({"schema":"video-content-v1", "source_sha256": source_digest.clone(), "settings": cache_settings}).to_string()
    } else {
        json!({"schema":"video-fresh-v1", "request_id": id, "settings": cache_settings}).to_string()
    };
    let cache = crate::media::video::cache::identity::cache_path(
        &job.source,
        &source_identity,
        source_digest.is_some(),
    )?;
    if source_digest.is_none() {
        source_identity = json!({"schema":"video-fresh-v1", "request_id": id,
            "fresh_cache": path(&cache)?, "settings": cache_settings})
        .to_string();
    }
    let media_source = path(&snapshot)?;
    let segment_duration = job
        .segment_duration
        .map(|v| i32::try_from(v).map_err(|_| "video segment duration is too large"))
        .transpose()?
        .unwrap_or(1);
    if segment_duration <= 0 {
        return Err("video segment duration must be positive".into());
    }
    let preparation = crate::media::video::prepare::job::run_scoped_with_source(
        &crate::media::video::prepare::job::Request {
            input_path: media_source.clone(),
            segment_enabled: job.segment_duration.is_some(),
            segment_duration,
            timeout_ms: job.timeout_ms,
            settings: None,
            progress: false,
            media: Some(crate::media::video::prepare::media::MediaSettings {
                workspace: path(&cache)?,
                cache_key: source_identity.clone(),
                conversion: crate::media::video::prepare::media::Conversion {
                    enabled: job.conversion.enabled,
                    ignore_frame_rate_mode: job.conversion.ignore_frame_rate_mode,
                    video_copy: job.conversion.video_copy,
                    audio_copy: job.conversion.audio_copy,
                    video_bitrate_kbps: job.conversion.video_bitrate_kbps,
                    audio_bitrate_kbps: job.conversion.audio_bitrate_kbps,
                    extra_options: job.conversion.extra_options.clone(),
                },
                start_seconds: job.segment_duration.map(|_| 0),
                duration_seconds: job.segment_duration,
            }),
        },
        &source,
        source_digest.is_some(),
        deadline,
        &cancel,
        &progress,
    )
    .map_err(|error| {
        if error.contains("cleanup unconfirmed") {
            work.retain.set(true);
        }
        format!("{error}; video cache retained at {}", cache.display())
    })?;
    if preparation["cache_reuse"].as_bool() != Some(source_digest.is_some()) {
        return Err(format!(
            "video preparation cache policy was not confirmed; cache retained at {}",
            cache.display()
        ));
    }
    progress.stage("verifying_source")?;
    if !crate::media::video::cache::source_digest::matches(
        Path::new(&job.source),
        &snapshot,
        deadline,
        &cancel,
    )
    .map_err(|error| format!("{error}; video cache retained at {}", cache.display()))?
    {
        return Err(format!(
            "video source changed during preparation; cache retained at {}",
            cache.display()
        ));
    }
    if source_digest.is_some() {
        crate::media::video::cache::identity::attest(&cache, &source_identity, &cancel)
            .map_err(|error| format!("{error}; video cache retained at {}", cache.display()))?;
    }
    let metadata = &preparation["metadata"];
    let width = dimension(metadata, "width")?;
    let height = dimension(metadata, "height")?;
    let prepared = &preparation["prepared"];
    let fps = prepared["fps"]
        .as_str()
        .ok_or("prepared video frame rate is unavailable")?
        .to_owned();
    let digits = prepared["digits"]
        .as_u64()
        .and_then(|v| u32::try_from(v).ok())
        .ok_or("video frame width is unavailable")?;
    let prepared_frames = PathBuf::from(
        prepared["frame_directory"]
            .as_str()
            .ok_or("prepared video frames are unavailable")?,
    );
    let count = prepared["frame_count"]
        .as_u64()
        .and_then(|v| usize::try_from(v).ok())
        .filter(|v| *v > 0)
        .ok_or("prepared video frame count is unavailable")?;
    let audio = prepared["audio_path"].as_str().map(str::to_owned);
    let custom = match (job.custom_width, job.custom_height) {
        (None, None) if job.scale.fract() == 0.0 => None,
        (None, None) => {
            let w = (f64::from(width) * job.scale).round();
            let h = (f64::from(height) * job.scale).round();
            if w < 1.0 || h < 1.0 || w > f64::from(u32::MAX) || h > f64::from(u32::MAX) {
                return Err("invalid video output dimensions".into());
            }
            let w = w as u32;
            let h = h as u32;
            Some((
                w.checked_add(w % 2).ok_or("video width overflow")?,
                h.checked_add(h % 2).ok_or("video height overflow")?,
            ))
        }
        (Some(w), Some(h)) if w > 0 && h > 0 => Some((w, h)),
        _ => return Err("invalid custom video dimensions".into()),
    };
    let requested = match custom {
        Some((w, h)) => w.div_ceil(width).max(h.div_ceil(height)).max(1),
        None if job.scale <= f64::from(u32::MAX) => job.scale as u32,
        None => return Err("video scale is too large".into()),
    };
    let cache_lease = crate::media::video::cache::cleanup::Lease::acquire(&cache)?;
    if preparation["segmented"].as_bool().unwrap_or(false) {
        let result = crate::media::video::upscale::segment::run(
            crate::media::video::upscale::segment::Context {
                application,
                id,
                job,
                preparation: &preparation,
                cache: &cache,
                work: &work.path,
                width,
                height,
                requested,
                custom,
                deadline,
                cancel: &cancel,
                progress: &progress,
                source_digest: source_digest.as_deref(),
                source_identity: &source_identity,
                media_source: &media_source,
                snapshot: &snapshot,
                interpolation_state: &interpolation_state,
            },
        );
        let mut outcome = complete(
            result,
            &cache,
            &work,
            &cache_lease,
            job.keep_cache,
            source_digest.is_none(),
        )?;
        if progress.automatic_uhd()? {
            outcome["automatic_uhd"] = json!(true);
        }
        return Ok(outcome);
    }
    let result = (|| -> Result<Value, String> {
        let mut frames = stage_frames(&prepared_frames, &work.path, &cancel)?;
        let mut frame_count = count;
        let mut output_digits = digits;
        let mut interpolated = false;
        let mut interpolation_warning = None;
        if let Some(settings) = job.interpolation.as_ref().filter(|s| !s.after_scale) {
            fs::create_dir(work.path.join("interpolation-before"))
                .map_err(|e| format!("reserve interpolation workspace: {e}"))?;
            match crate::engines::frame::workflow::run(
                crate::engines::frame::workflow::RunRequest {
                    application,
                    settings,
                    input: &frames,
                    workspace: &work.path.join("interpolation-before"),
                    deadline,
                    cancel: &cancel,
                    progress: &progress,
                    reduced_threads: &interpolation_state,
                },
            ) {
                Ok(output) => {
                    frames = output.frames;
                    frame_count = output.frame_count as usize;
                    output_digits = output.digits;
                    interpolated = true;
                }
                Err(crate::engines::frame::workflow::Error::Engine(error))
                    if !cancel.is_cancelled() && Instant::now() < deadline =>
                {
                    interpolation_warning = Some(error)
                }
                Err(
                    crate::engines::frame::workflow::Error::Engine(error)
                    | crate::engines::frame::workflow::Error::Fatal(error),
                ) => return Err(error),
            }
        }
        let devices: Vec<_> = job
            .devices
            .iter()
            .map(|gpu| crate::media::video::scale::VideoGpu {
                id: gpu.id.clone(),
                tile: gpu.tile,
            })
            .collect();
        let threads = if devices.is_empty()
            || matches!(job.engine.as_str(), "waifu2x-converter" | "anime4k")
        {
            format!("{0}:{0}:{0}", job.threads)
        } else {
            crate::media::video::scale::multi_gpu(&devices, job.threads)?.1
        };
        let plan = crate::media::video::scale::EngineRequest {
            id: id.into(),
            engine: job.engine.clone(),
            input: frames,
            workspace: work.path.clone(),
            expected_frames: frame_count,
            scale: requested,
            denoise: job.denoise,
            model: job.model.clone(),
            tta: job.tta,
            always_use_2x: false,
            threads: Some(threads),
            retry_count: job.retry_count,
            force_retry_count: 0,
            caffe: job.caffe.clone(),
            converter: job.converter.clone(),
            converter_devices: if matches!(job.engine.as_str(), "waifu2x-converter" | "anime4k") {
                devices.clone()
            } else {
                Vec::new()
            },
            anime: job.anime.clone(),
        };
        let scaled = crate::media::video::scale::run(
            application,
            &plan,
            deadline,
            &cancel,
            &mut |_| {
                if cancel.is_cancelled() {
                    return Err("video processing cancelled".into());
                }
                if devices.is_empty()
                    || matches!(job.engine.as_str(), "waifu2x-converter" | "anime4k")
                {
                    Ok(crate::media::video::scale::Device {
                        gpu: job.gpu.clone(),
                        tile: Some(job.tile.to_string()),
                    })
                } else {
                    Ok(crate::media::video::scale::multi_gpu(&devices, job.threads)?.0)
                }
            },
            &mut |pass, passes, attempt, _, output, complete| {
                progress.scale_pass(pass, passes, attempt, output, frame_count as u64, complete)
            },
        )?;
        let mut output_frames = scaled.frames.clone();
        if let Some(settings) = job.interpolation.as_ref().filter(|s| s.after_scale) {
            fs::create_dir(work.path.join("interpolation-after"))
                .map_err(|e| format!("reserve interpolation workspace: {e}"))?;
            match crate::engines::frame::workflow::run(
                crate::engines::frame::workflow::RunRequest {
                    application,
                    settings,
                    input: &output_frames,
                    workspace: &work.path.join("interpolation-after"),
                    deadline,
                    cancel: &cancel,
                    progress: &progress,
                    reduced_threads: &interpolation_state,
                },
            ) {
                Ok(output) => {
                    output_frames = output.frames;
                    output_digits = output.digits;
                    interpolated = true;
                }
                Err(crate::engines::frame::workflow::Error::Engine(error))
                    if !cancel.is_cancelled() && Instant::now() < deadline =>
                {
                    interpolation_warning = Some(error)
                }
                Err(
                    crate::engines::frame::workflow::Error::Engine(error)
                    | crate::engines::frame::workflow::Error::Fatal(error),
                ) => return Err(error),
            }
        }
        let output_fps = if interpolated {
            interpolated_fps(
                &fps,
                job.interpolation
                    .as_ref()
                    .ok_or("interpolation settings unavailable")?
                    .fps_multiple,
            )?
        } else {
            fps.clone()
        };
        let frame_file = fs::read_dir(&scaled.frames)
            .map_err(|e| format!("scaled video frames: {e}"))?
            .next()
            .ok_or("scaled video frames are empty")?
            .map_err(|e| e.to_string())?
            .path();
        let frame = png::Decoder::new(std::io::BufReader::new(
            fs::File::open(frame_file).map_err(|e| e.to_string())?,
        ))
        .read_info()
        .map_err(|e| format!("scaled video frame: {e}"))?;
        let policy_size = match custom {
            Some(size) => Some(size),
            None if scaled.scale != requested => Some((
                width.checked_mul(requested).ok_or("video width overflow")?,
                height
                    .checked_mul(requested)
                    .ok_or("video height overflow")?,
            )),
            None => None,
        };
        let policy =
            crate::media::video::policy::run(&crate::media::video::policy::VideoPolicy::Output {
                width: i32::try_from(frame.info().width).map_err(|_| "video width is too large")?,
                height: i32::try_from(frame.info().height)
                    .map_err(|_| "video height is too large")?,
                fps: fps.clone(),
                interpolation_multiple: job.interpolation.as_ref().map(|s| s.fps_multiple),
                bitrate_kbps: job.bitrate_kbps,
                custom_resolution: custom.is_some(),
                custom_width: policy_size
                    .map(|size| i32::try_from(size.0).map_err(|_| "video width is too large"))
                    .transpose()?
                    .unwrap_or(0),
                custom_height: policy_size
                    .map(|size| i32::try_from(size.1).map_err(|_| "video height is too large"))
                    .transpose()?
                    .unwrap_or(0),
                overscaled: scaled.scale != requested,
                source_width: i32::try_from(width).map_err(|_| "video width is too large")?,
                source_height: i32::try_from(height).map_err(|_| "video height is too large")?,
                scale: i32::try_from(requested).map_err(|_| "video scale is too large")?,
                aspect: job.aspect.clone(),
            })?;
        let mut options: Vec<String> = policy["options"]
            .as_array()
            .ok_or("video output options unavailable")?
            .iter()
            .map(|v| {
                v.as_str()
                    .map(str::to_owned)
                    .ok_or("invalid video output option")
            })
            .collect::<Result<_, _>>()?;
        if audio.is_some() {
            options.extend(job.audio_output_options.iter().cloned());
        }
        options.extend(job.output_options.iter().cloned());
        let label = custom
            .map(|(w, h)| format!("{w}x{h}"))
            .unwrap_or_else(|| format!("{}x", job.scale));
        let assembly = crate::media::video::output::assembly::Assembly {
            source: job.source.clone(),
            source_snapshot: Some(path(&snapshot)?),
            dimensions: label,
            denoise: Some(job.denoise),
            input: crate::media::video::output::assembly::Input::Frames {
                frame_directory: path(&output_frames)?,
                fps: output_fps,
                digits: output_digits,
            },
            audio_path: audio,
            denoise_level: job.denoise_level,
            options,
            timeout_ms: job.timeout_ms,
            keep_cache: job.keep_cache,
            delete_original: job.delete_original,
            replace_original: job.replace_original,
            trash_original: job.trash_original,
            trash_replaced: job.trash_replaced,
            output_directory: job.output_directory.clone(),
            keep_name: job.keep_name,
            keep_parent: job.keep_parent,
            overwrite: job.overwrite,
        };
        progress.stage("verifying_source")?;
        if !crate::media::video::cache::source_digest::matches(
            Path::new(&job.source),
            &snapshot,
            deadline,
            &cancel,
        )? {
            return Err("video source changed during processing".into());
        }
        progress.stage("assembling")?;
        let mut outcome =
            crate::media::video::output::assembly::run_scoped(id, &assembly, deadline, &cancel)?;
        if let Some(warning) = interpolation_warning {
            let existing = outcome["warning"].as_str().unwrap_or("").to_owned();
            outcome["warning"] = json!(if existing.is_empty() {
                format!("Interpolation failed: {warning}")
            } else {
                format!("Interpolation failed: {warning}\n{existing}")
            });
        }
        if let Some(warning) = prepared["audio_warning"]
            .as_str()
            .filter(|value| !value.is_empty())
        {
            let existing = outcome["warning"].as_str().unwrap_or("").to_owned();
            outcome["warning"] = json!(if existing.is_empty() {
                warning.to_owned()
            } else {
                format!("{warning}\n{existing}")
            });
        }
        Ok(outcome)
    })();
    let result = result.map_err(|error| {
        let warning = prepared["audio_warning"]
            .as_str()
            .filter(|value| !value.is_empty());
        warning.map_or(error.clone(), |warning| format!("{error}; {warning}"))
    });
    let mut outcome = complete(
        result,
        &cache,
        &work,
        &cache_lease,
        job.keep_cache,
        source_digest.is_none(),
    )?;
    if progress.automatic_uhd()? {
        outcome["automatic_uhd"] = json!(true);
    }
    Ok(outcome)
}
