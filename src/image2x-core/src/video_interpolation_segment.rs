//! Segmented preparation and interpolation; the parent owns the cache lease.

use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::Instant;

use serde_json::Value;

use crate::frame_cancel::Cancellation;
use crate::video_upscale_job::{path, Request};

static NEXT_CLIP: AtomicU64 = AtomicU64::new(0);

pub(super) fn run(
    application: &Path, job: &Request, first: &Value, cache: &Path, work: &Path,
    source: &Path, snapshot: &Path, identity: &str, reuse: bool, length: u32, first_duration: u32,
    fps: &str, options: &[String], deadline: Instant, cancel: &Cancellation,
    progress: &crate::video_job_progress::Lease, interpolation_state: &AtomicBool,
) -> Result<Vec<String>, String> {
    let settings = job.interpolation.as_ref().ok_or("interpolation settings are required")?;
    let duration = first["metadata"]["duration"].as_str()
        .and_then(|v| v.parse::<f64>().ok())
        .filter(|v| v.is_finite() && *v > 0.0 && *v <= f64::from(u32::MAX))
        .ok_or("video duration unavailable for segmented processing")?.ceil() as u32;
    let segment_length = i32::try_from(length).map_err(|_| "video segment duration is too large")?;
    if segment_length <= 0 { return Err("video segment duration must be positive".into()); }
    let root = cache.join("segments");
    let clips_dir = root.join("clips");
    let checkpoint = root.join("video.ini");
    match fs::create_dir(&root) {
        Ok(()) => {
            let mut owner = OpenOptions::new().write(true).create_new(true)
                .open(root.join(".owner")).map_err(|e| format!("video cache ownership: {e}"))?;
            owner.write_all(identity.as_bytes()).and_then(|()| owner.sync_all())
                .map_err(|e| format!("video cache ownership: {e}"))?;
            fs::create_dir(&clips_dir).map_err(|e| format!("reserve video clips: {e}"))?;
            crate::video_progress::initialize(&crate::video_progress::VideoConfig {
                path: path(&checkpoint)?, scale_ratio: 0, denoise_level: 0,
                custom_enabled: false, custom_height: 0, custom_width: 0,
                engine: String::new(), segmented: true, clips_path: path(&clips_dir)?,
                clips_name: "clips".into(), interpolation: true,
                fps_multiple: i32::try_from(settings.fps_multiple).map_err(|_| "interpolation multiplier too large")?,
            })?;
        }
        Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {
            if !fs::symlink_metadata(&root).map_err(|e| format!("video cache: {e}"))?.file_type().is_dir()
                || fs::read(root.join(".owner")).map_err(|e| format!("video cache ownership: {e}"))? != identity.as_bytes()
                || !fs::symlink_metadata(&clips_dir).map_err(|e| format!("video clip cache: {e}"))?.file_type().is_dir()
            {
                return Err("video segment cache ownership is unconfirmed".into());
            }
        }
        Err(error) => return Err(format!("reserve video segment cache: {error}")),
    }
    let duration_i32 = i32::try_from(duration).map_err(|_| "video duration too large")?;
    let state = crate::video_orchestration::next(&crate::video_orchestration::SegmentRequest {
        path: path(&checkpoint)?, duration: duration_i32, segment_duration: segment_length,
    })?;
    let mut start = state["start_time"].as_i64().and_then(|n| u32::try_from(n).ok())
        .ok_or("invalid video segment checkpoint")?;
    let last = state["last_clip"].as_i64().and_then(|n| i32::try_from(n).ok())
        .filter(|n| *n >= -1).ok_or("invalid video clip checkpoint")?;
    let resumed_duration = state["old_duration"].as_i64().and_then(|n| u32::try_from(n).ok())
        .filter(|n| *n > 0);
    let resumed_split = state["split_complete"].as_bool().ok_or("invalid video split checkpoint")?;
    let mut clips = Vec::new();
    for number in 0..=last {
        let clip = clips_dir.join(format!("{number}.mp4"));
        let metadata = fs::symlink_metadata(&clip).map_err(|e| format!("cached video clip: {e}"))?;
        if !metadata.file_type().is_file() || metadata.len() == 0 {
            return Err("cached video clip is invalid".into());
        }
        clips.push(path(&clip)?);
    }
    while start < duration {
        if cancel.is_cancelled() { return Err("video processing cancelled".into()); }
        let part_length = if clips.len() == (last + 1) as usize {
            resumed_duration.unwrap_or(length.min(duration - start))
        } else {
            length.min(duration - start)
        };
        let continuing = clips.len() == (last + 1) as usize;
        cancel.run_if_active(|| crate::video_progress::write(&crate::video_progress::Progress {
            path: path(&checkpoint)?, start_time: i32::try_from(start).map_err(|_| "video start too large")?,
            split_complete: continuing && resumed_split, scale_complete: false,
            old_segment_duration: i32::try_from(part_length).map_err(|_| "video segment too large")?,
            last_video_clip: i32::try_from(clips.len()).map_err(|_| "too many video clips")? - 1,
        }))?;
        progress.segment_context(start, part_length, duration)?;
        let prepared = if start == 0 && part_length == first_duration {
            first.clone()
        } else {
            let c = &job.conversion;
            let segment_cache = cache.join(format!("segment-{start}-{part_length}"));
            let preparation_duration = match fs::read(segment_cache.join(".image2x-owner")) {
                Ok(bytes) => {
                    let owner: Value = serde_json::from_slice(&bytes).map_err(|e| format!("video cache identity: {e}"))?;
                    owner["segment_duration"].as_i64().and_then(|v| i32::try_from(v).ok())
                        .filter(|v| *v > 0).ok_or("invalid video cache segment duration")?
                }
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => segment_length,
                Err(error) => return Err(format!("video cache identity: {error}")),
            };
            crate::video_prepare::run_scoped_with_source(&crate::video_prepare::Request {
                input_path: path(snapshot)?, segment_enabled: true, segment_duration: preparation_duration,
                timeout_ms: job.timeout_ms, settings: None, progress: false,
                media: Some(crate::video_prepare_media::MediaSettings {
                    workspace: path(&segment_cache)?, cache_key: identity.to_owned(),
                    conversion: crate::video_prepare_media::Conversion {
                        enabled: c.enabled, ignore_frame_rate_mode: c.ignore_frame_rate_mode,
                        video_copy: c.video_copy, audio_copy: c.audio_copy,
                        video_bitrate_kbps: c.video_bitrate_kbps, audio_bitrate_kbps: c.audio_bitrate_kbps,
                        extra_options: c.extra_options.clone(),
                    },
                    start_seconds: Some(start), duration_seconds: Some(part_length),
                }),
            }, source, reuse, deadline, cancel, progress)?
        };
        if prepared["cache_reuse"].as_bool() != Some(reuse) {
            return Err("video segment preparation cache policy was not confirmed".into());
        }
        let data = &prepared["prepared"];
        if continuing && resumed_split && data["resumed"].as_bool() != Some(true) {
            return Err("saved video segment split could not be resumed".into());
        }
        cancel.run_if_active(|| crate::video_progress::write(&crate::video_progress::Progress {
            path: path(&checkpoint)?, start_time: i32::try_from(start).map_err(|_| "video start too large")?,
            split_complete: true, scale_complete: true,
            old_segment_duration: i32::try_from(part_length).map_err(|_| "video segment too large")?,
            last_video_clip: i32::try_from(clips.len()).map_err(|_| "too many video clips")? - 1,
        }))?;
        let segment_fps = data["fps"].as_str().ok_or("video segment frame rate unavailable")?;
        if crate::video_upscale_job::interpolated_fps(segment_fps, settings.fps_multiple)? != fps {
            return Err("video segment frame rate changed".into());
        }
        let frames = Path::new(data["frame_directory"].as_str().ok_or("video segment frames unavailable")?);
        let segment_work = work.join(format!("interpolation-segment-{}", clips.len()));
        fs::create_dir(&segment_work).map_err(|e| format!("reserve interpolation segment: {e}"))?;
        // The workflow reaps its process before returning; failures preserve the workspace.
        let output = crate::frame_workflow::run(application, settings, frames, &segment_work, deadline, cancel, progress, interpolation_state)
            .map_err(|error| match error {
                crate::frame_workflow::Error::Engine(error) | crate::frame_workflow::Error::Fatal(error) => error,
            })?;
        progress.segment(start, part_length, duration, false)?;
        let clip = clips_dir.join(format!("{}.mp4", clips.len()));
        let staged_clip = segment_work.join("clip.mp4");
        crate::video_media::run_scoped(&crate::video_media::VideoMediaRequest::AssembleFrames {
            frame_directory: path(&output.frames)?, output_path: path(&staged_clip)?, audio_path: None,
            denoise_level: None, fps: fps.to_owned(), digits: output.digits,
            options: options.to_vec(), timeout_ms: job.timeout_ms,
        }, deadline, cancel)?;
        if fs::metadata(&staged_clip).map_err(|e| format!("video segment clip: {e}"))?.len() == 0 {
            return Err("video segment clip is empty".into());
        }
        let (temporary, mut output) = loop {
            let temporary = clips_dir.join(format!(".clip-{}-{}.tmp", std::process::id(),
                NEXT_CLIP.fetch_add(1, Ordering::Relaxed)));
            match OpenOptions::new().write(true).create_new(true).open(&temporary) {
                Ok(file) => break (temporary, file),
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(format!("reserve video clip: {error}")),
            }
        };
        let copied = (|| -> Result<(), String> {
            let mut input = fs::File::open(&staged_clip).map_err(|e| format!("video clip staging: {e}"))?;
            let mut buffer = [0u8; 65536];
            loop {
                if cancel.is_cancelled() { return Err("video processing cancelled".into()); }
                let count = input.read(&mut buffer).map_err(|e| format!("read video clip: {e}"))?;
                if count == 0 { break; }
                output.write_all(&buffer[..count]).map_err(|e| format!("write video clip: {e}"))?;
            }
            output.sync_all().map_err(|e| format!("sync video clip: {e}"))
        })();
        drop(output);
        if let Err(error) = copied {
            let _ = fs::remove_file(&temporary);
            return Err(error);
        }
        let published = cancel.run_if_active(|| {
            if clip.exists() {
                if !fs::symlink_metadata(&clip).map_err(|e| format!("video clip: {e}"))?.file_type().is_file() {
                    return Err("unfinished video clip is not a regular file".into());
                }
                fs::remove_file(&clip).map_err(|e| format!("remove unfinished video clip: {e}"))?;
            }
            fs::rename(&temporary, &clip).map_err(|e| format!("publish video clip: {e}"))?;
            crate::video_progress::advance(&crate::video_progress::SegmentAdvance {
                path: path(&checkpoint)?, start_time: i32::try_from(start).map_err(|_| "video start too large")?,
                segment_duration: i32::try_from(part_length).map_err(|_| "video segment too large")?,
                video_clip: i32::try_from(clips.len()).map_err(|_| "too many video clips")?,
            }).map(|_| ())
        });
        if published.is_err() { let _ = fs::remove_file(&temporary); }
        published?;
        clips.push(path(&clip)?);
        if !job.keep_cache {
            fs::remove_dir_all(&segment_work).map_err(|e| format!("video segment workspace retained: {e}"))?;
        }
        progress.segment(start, part_length, duration, true)?;
        start = start.checked_add(part_length).ok_or("video segment position overflow")?;
    }
    Ok(clips)
}
