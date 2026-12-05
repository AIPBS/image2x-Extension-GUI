//! Interpolation-only video coordination using the shared preparation and assembly.

use std::cell::Cell;
use std::collections::HashSet;
use std::fs;
use std::path::Path;
use std::sync::{atomic::AtomicBool, Arc};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::upscale::job::{dimension, interpolated_fps, path, Request, Workspace};

#[path = "segment.rs"]
mod segment;

/// Run an interpolation-only job. The request's interpolation settings are required;
/// scaling fields are ignored.
pub(crate) fn run(
    application: &Path,
    id: &str,
    job: &Request,
    notice: Arc<AtomicBool>,
) -> Result<Value, String> {
    let settings = job
        .interpolation
        .as_ref()
        .ok_or("interpolation settings are required")?;
    let interpolation_state = match job.queue_row {
        Some(row) => crate::state::queue::slots::interpolation_state(row)?,
        None => Arc::new(AtomicBool::new(false)),
    };
    if job.timeout_ms == 0 {
        return Err("video timeout must be positive".into());
    }
    if job.segment_duration == Some(0) {
        return Err("video segment duration must be positive".into());
    }
    let segment_duration = job
        .segment_duration
        .map(|v| i32::try_from(v).map_err(|_| "video segment duration is too large"))
        .transpose()?;
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(job.timeout_ms))
        .ok_or("video timeout is too large")?;
    let cancel = Cancellation::register(id)?;
    let progress = crate::media::video::job_progress::Lease::register_with_notice(id, notice)?;
    progress.stage("identifying_source")?;
    let work = Workspace {
        path: crate::media::gif::media::workspace()?,
        retain: Cell::new(false),
    };
    let source = fs::canonicalize(&job.source).map_err(|e| format!("video source: {e}"))?;
    let before = crate::media::video::cache::source_digest::read(&source, deadline, &cancel)?;
    let mut snapshot = work.path.join("source-copy");
    if let Some(extension) = source.extension() {
        snapshot.set_extension(extension);
    }
    crate::media::video::cache::source_digest::snapshot(&source, &snapshot, deadline, &cancel)?;
    if !crate::media::video::cache::source_digest::matches(&source, &snapshot, deadline, &cancel)? {
        return Err("video source changed while it was being copied".into());
    }
    let digest = if before.is_some() {
        crate::media::video::cache::source_digest::read(&snapshot, deadline, &cancel)?
    } else {
        None
    };
    if before.is_some() && before != digest {
        return Err("video source changed while it was being copied".into());
    }
    let mut cache_settings =
        serde_json::to_value(job).map_err(|e| format!("video settings: {e}"))?;
    let cache_object = cache_settings
        .as_object_mut()
        .ok_or("invalid video settings")?;
    cache_object.remove("queue_row");
    cache_object.insert(
        "segment_duration".into(),
        json!(job.segment_duration.is_some()),
    );
    let mut identity = if digest.is_some() {
        json!({"schema":"video-content-v1", "source_sha256": digest, "settings": cache_settings, "mode":"interpolation"}).to_string()
    } else {
        json!({"schema":"video-fresh-v1", "request_id":id, "settings":cache_settings, "mode":"interpolation"}).to_string()
    };
    let cache =
        crate::media::video::cache::identity::cache_path(&job.source, &identity, digest.is_some())?;
    if digest.is_none() {
        identity = json!({"schema":"video-fresh-v1", "request_id":id, "fresh_cache":path(&cache)?,
            "settings":cache_settings, "mode":"interpolation"})
        .to_string();
    }
    let checkpoint = cache.join("segments").join("video.ini");
    let mut missing_split = cache.join("segments").exists() && !cache.join("frames").is_dir();
    let mut protect_root_split = false;
    if checkpoint.is_file() {
        let bytes = fs::read(&checkpoint).map_err(|e| format!("video checkpoint: {e}"))?;
        let values = crate::state::settings::qt_ini::parse(&bytes, true)
            .map_err(|e| format!("video checkpoint: {e}"))?;
        let text = |key: &str| match values.get(key) {
            Some(crate::state::settings::qt_ini::IniValue::String(value)) => Some(value.as_str()),
            _ => None,
        };
        if matches!(text("Progress/isSplitComplete"), Some("true" | "1")) {
            let start = text("Progress/StartTime")
                .and_then(|v| v.parse::<u32>().ok())
                .ok_or("invalid video segment start")?;
            let duration = text("Progress/OLDSegmentDuration")
                .and_then(|v| v.parse::<u32>().ok())
                .filter(|v| *v > 0)
                .ok_or("invalid saved video segment duration")?;
            let root_duration = fs::read(cache.join(".image2x-owner"))
                .ok()
                .and_then(|bytes| serde_json::from_slice::<Value>(&bytes).ok())
                .and_then(|owner| owner["settings"]["duration_seconds"].as_u64())
                .and_then(|v| u32::try_from(v).ok());
            let eof_split = matches!(text("Progress/EofSplit"), Some("true" | "1"));
            let prepared_split = match text("Progress/PreparedSplit") {
                None | Some("false" | "0" | "") => false,
                Some("true" | "1") => true,
                _ => return Err("invalid prepared video split checkpoint".into()),
            };
            let frames = if eof_split && prepared_split {
                cache
                    .join(format!("segment-{start}-eof-prepared"))
                    .join("frames")
            } else if prepared_split {
                cache
                    .join(format!("segment-{start}-{duration}-prepared"))
                    .join("frames")
            } else if eof_split {
                cache.join(format!("segment-{start}-eof")).join("frames")
            } else if start == 0 && root_duration == Some(duration) {
                protect_root_split = true;
                cache.join("frames")
            } else {
                cache
                    .join(format!("segment-{start}-{duration}"))
                    .join("frames")
            };
            missing_split |= !frames.is_dir();
            if !missing_split {
                crate::media::video::prepare::media::validate_saved_split(&frames).map_err(
                    |error| format!("{error}; video cache retained at {}", cache.display()),
                )?;
            }
        }
    }
    if missing_split {
        return Err(format!(
            "saved video split is missing; video cache retained at {}",
            cache.display()
        ));
    }
    let owner = match fs::read(cache.join(".image2x-owner")) {
        Ok(bytes) => Some(
            serde_json::from_slice::<Value>(&bytes)
                .map_err(|e| format!("video cache identity: {e}"))?,
        ),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
        Err(error) => return Err(format!("video cache identity: {error}")),
    };
    let preparation_segment_duration = owner
        .as_ref()
        .and_then(|v| v["segment_duration"].as_i64())
        .and_then(|v| i32::try_from(v).ok())
        .filter(|v| *v > 0)
        .unwrap_or(segment_duration.unwrap_or(1));
    let first_duration = if let Some(length) = job.segment_duration {
        let cached = owner
            .as_ref()
            .and_then(|v| v["settings"]["duration_seconds"].as_u64())
            .and_then(|v| u32::try_from(v).ok())
            .filter(|v| *v > 0);
        if let Some(cached) = cached {
            cached
        } else {
            if checkpoint.is_file() {
                let bytes = fs::read(&checkpoint).map_err(|e| format!("video checkpoint: {e}"))?;
                let values = crate::state::settings::qt_ini::parse(&bytes, true)
                    .map_err(|e| format!("video checkpoint: {e}"))?;
                match values.get("Progress/OLDSegmentDuration") {
                    Some(crate::state::settings::qt_ini::IniValue::String(value)) => value
                        .parse::<u32>()
                        .ok()
                        .filter(|v| *v > 0)
                        .unwrap_or(length),
                    _ => length,
                }
            } else {
                length
            }
        }
    } else {
        0
    };
    let c = &job.conversion;
    let preparation_request = crate::media::video::prepare::job::Request {
        input_path: path(&snapshot)?,
        segment_enabled: segment_duration.is_some(),
        segment_duration: preparation_segment_duration,
        timeout_ms: job.timeout_ms,
        settings: None,
        progress: false,
        media: Some(crate::media::video::prepare::media::MediaSettings {
            workspace: path(&cache)?,
            cache_key: identity.clone(),
            conversion: crate::media::video::prepare::media::Conversion {
                enabled: c.enabled,
                ignore_frame_rate_mode: c.ignore_frame_rate_mode,
                video_copy: c.video_copy,
                audio_copy: c.audio_copy,
                video_bitrate_kbps: c.video_bitrate_kbps,
                audio_bitrate_kbps: c.audio_bitrate_kbps,
                extra_options: c.extra_options.clone(),
            },
            start_seconds: segment_duration.map(|_| 0),
            duration_seconds: job.segment_duration.map(|_| first_duration),
        }),
    };
    let first_segment = if job.segment_duration.is_some() {
        Some(crate::media::video::prepare::job::run_scoped_segment(
            &preparation_request,
            deadline,
            &cancel,
            &progress,
            &crate::media::video::prepare::job::Source {
                original_source: Some(&source),
                prepared_input: None,
                reuse_cache: digest.is_some(),
                protect_split: protect_root_split,
            },
        ))
    } else {
        None
    };
    let prepared = match first_segment.as_ref() {
        Some(Ok(value)) => Ok(value.value().clone()),
        Some(Err(error)) => Err(error.clone()),
        None => crate::media::video::prepare::job::run_scoped_with_source(
            &preparation_request,
            &source,
            digest.is_some(),
            deadline,
            &cancel,
            &progress,
        ),
    }
    .map_err(|error| {
        if error.contains("cleanup unconfirmed") {
            work.retain.set(true);
        }
        format!("{error}; video cache retained at {}", cache.display())
    })?;
    if prepared["cache_reuse"].as_bool() != Some(digest.is_some()) {
        return Err(format!(
            "video preparation cache policy was not confirmed; cache retained at {}",
            cache.display()
        ));
    }
    if !crate::media::video::cache::source_digest::matches(&source, &snapshot, deadline, &cancel)? {
        return Err(format!(
            "video source changed during preparation; cache retained at {}",
            cache.display()
        ));
    }
    if digest.is_some() {
        crate::media::video::cache::identity::attest(&cache, &identity, &cancel)?;
    }
    // The cache lease covers the engine child and final publication, not just preparation.
    let lease = crate::media::video::cache::cleanup::Lease::acquire(&cache)?;
    let result = (|| -> Result<Value, String> {
        let data = &prepared["prepared"];
        let fps = data["fps"]
            .as_str()
            .ok_or("prepared video frame rate unavailable")?;
        let output_fps = interpolated_fps(fps, settings.fps_multiple)?;
        let width = dimension(&prepared["metadata"], "width")?;
        let height = dimension(&prepared["metadata"], "height")?;
        let policy =
            crate::media::video::policy::run(&crate::media::video::policy::VideoPolicy::Output {
                width: i32::try_from(width).map_err(|_| "video width is too large")?,
                height: i32::try_from(height).map_err(|_| "video height is too large")?,
                fps: fps.to_owned(),
                interpolation_multiple: Some(settings.fps_multiple),
                bitrate_kbps: job.bitrate_kbps,
                custom_resolution: false,
                custom_width: 0,
                custom_height: 0,
                overscaled: false,
                source_width: i32::try_from(width).map_err(|_| "video width is too large")?,
                source_height: i32::try_from(height).map_err(|_| "video height is too large")?,
                scale: 1,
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
        let audio = data["audio_path"].as_str().map(str::to_owned);
        let mut final_options = options.clone();
        if audio.is_some() {
            final_options.extend(job.audio_output_options.iter().cloned());
        }
        final_options.extend(job.output_options.iter().cloned());
        options.extend(job.output_options.iter().cloned());
        let input = if let Some(segment_length) = job.segment_duration {
            let clips = segment::run(segment::Context {
                application,
                job,
                first: first_segment
                    .as_ref()
                    .ok_or("video segment preparation unavailable")?
                    .as_ref()
                    .map_err(Clone::clone)?,
                cache: &cache,
                work: &work.path,
                source: &source,
                snapshot: &snapshot,
                identity: &identity,
                reuse: digest.is_some(),
                length: segment_length,
                first_duration,
                fps: &output_fps,
                options: &options,
                deadline,
                cancel: &cancel,
                progress: &progress,
                interpolation_state: &interpolation_state,
            })?;
            crate::media::video::output::assembly::Input::Clips { clips }
        } else {
            let frames = Path::new(
                data["frame_directory"]
                    .as_str()
                    .ok_or("prepared video frames unavailable")?,
            );
            let interpolation_work = work.path.join("interpolation");
            fs::create_dir(&interpolation_work)
                .map_err(|e| format!("reserve interpolation workspace: {e}"))?;
            let output =
                crate::engines::frame::workflow::run(crate::engines::frame::workflow::RunRequest {
                    application,
                    settings,
                    input: frames,
                    workspace: &interpolation_work,
                    deadline,
                    cancel: &cancel,
                    progress: &progress,
                    reduced_threads: &interpolation_state,
                })
                .map_err(|error| match error {
                    crate::engines::frame::workflow::Error::Engine(error)
                    | crate::engines::frame::workflow::Error::Fatal(error) => error,
                })?;
            crate::media::video::output::assembly::Input::Frames {
                frame_directory: path(&output.frames)?,
                fps: output_fps,
                digits: output.digits,
            }
        };
        let assembly = crate::media::video::output::assembly::Assembly {
            source: job.source.clone(),
            source_snapshot: Some(path(&snapshot)?),
            dimensions: "1x".into(),
            denoise: None,
            input,
            audio_path: audio,
            denoise_level: job.denoise_level,
            options: final_options,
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
            &source, &snapshot, deadline, &cancel,
        )? {
            return Err("video source changed during processing".into());
        }
        progress.stage("assembling")?;
        let mut outcome = crate::media::video::output::assembly::run_interpolation_scoped(
            id, &assembly, deadline, &cancel,
        )?;
        if let Some(warning) = data["audio_warning"].as_str().filter(|v| !v.is_empty()) {
            let previous = outcome["warning"].as_str().unwrap_or("");
            outcome["warning"] = json!(if previous.is_empty() {
                warning.to_owned()
            } else {
                format!("{warning}\n{previous}")
            });
        }
        Ok(outcome)
    })();
    match result {
        Err(error) => {
            work.retain.set(true);
            if error.contains("cleanup unconfirmed") {
                lease.retain_lock();
            }
            let release = lease
                .release()
                .err()
                .map_or(String::new(), |e| format!("; {e}"));
            Err(format!(
                "{error}; video workspace retained at {}; video cache retained at {}{release}",
                work.path.display(),
                cache.display()
            ))
        }
        Ok(mut value) => {
            if progress.automatic_uhd()? {
                value["automatic_uhd"] = json!(true);
            }
            let mut warnings = Vec::new();
            if job.keep_cache {
                work.retain.set(true);
                value["cache_path"] = json!(path(&cache)?);
                warnings.push(format!(
                    "Video workspace retained at {}",
                    work.path.display()
                ));
            } else if let Err(error) = lease.cleanup(&HashSet::new(), true) {
                value["cache_path"] = json!(path(&cache)?);
                warnings.push(error);
            }
            if let Err(error) = lease.release() {
                warnings.push(error);
            }
            if digest.is_none() {
                warnings.push(
                    "Source digest unavailable; this job used a fresh, non-reusable snapshot."
                        .into(),
                );
            }
            if let Some(warning) = value["warning"].as_str().filter(|v| !v.is_empty()) {
                warnings.push(warning.to_owned());
            }
            if !warnings.is_empty() {
                value["warning"] = json!(warnings.join("\n"));
            }
            Ok(value)
        }
    }
}
