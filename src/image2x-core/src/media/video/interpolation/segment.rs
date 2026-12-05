//! Segmented preparation and interpolation; the parent owns the cache lease.

use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::Instant;

use serde_json::Value;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::upscale::job::{path, Request};

static NEXT_CLIP: AtomicU64 = AtomicU64::new(0);

fn container_duration(value: &Value) -> Result<Option<u32>, String> {
    let Some(value) = value
        .as_str()
        .and_then(|v| v.parse::<f64>().ok())
        .filter(|v| *v > 0.0)
    else {
        return Ok(None);
    };
    if !value.is_finite() {
        return Err("video duration too large".into());
    }
    let rounded = value.ceil();
    if rounded > f64::from(i32::MAX) {
        return Err("video duration too large".into());
    }
    Ok(Some(rounded as u32))
}

/// Borrowed inputs for one interpolation-only segment run. The parent job owns
/// the cache lease and every referenced path for the whole run.
pub(super) struct Context<'a> {
    pub application: &'a Path,
    pub job: &'a Request,
    pub first: &'a crate::media::video::prepare::job::SegmentPreparation,
    pub cache: &'a Path,
    pub work: &'a Path,
    pub source: &'a Path,
    pub snapshot: &'a Path,
    pub identity: &'a str,
    pub reuse: bool,
    pub length: u32,
    pub first_duration: u32,
    pub fps: &'a str,
    pub options: &'a [String],
    pub deadline: Instant,
    pub cancel: &'a Cancellation,
    pub progress: &'a crate::media::video::job_progress::Lease,
    pub interpolation_state: &'a AtomicBool,
}

pub(super) fn run(context: Context<'_>) -> Result<Vec<String>, String> {
    let Context {
        application,
        job,
        first,
        cache,
        work,
        source,
        snapshot,
        identity,
        reuse,
        length,
        first_duration,
        fps,
        options,
        deadline,
        cancel,
        progress,
        interpolation_state,
    } = context;
    let settings = job
        .interpolation
        .as_ref()
        .ok_or("interpolation settings are required")?;
    let first_value = first.value();
    let source_duration = container_duration(&first_value["metadata"]["duration"])?
        .ok_or("video duration unavailable for segmented processing")?;
    let prepared_duration =
        container_duration(&first_value["prepared"]["input_duration"])?.unwrap_or(source_duration);
    let mut duration = source_duration.max(prepared_duration);
    let segment_length =
        i32::try_from(length).map_err(|_| "video segment duration is too large")?;
    if segment_length <= 0 {
        return Err("video segment duration must be positive".into());
    }
    let root = cache.join("segments");
    let clips_dir = root.join("clips");
    let checkpoint = root.join("video.ini");
    match fs::create_dir(&root) {
        Ok(()) => {
            let mut owner = OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(root.join(".owner"))
                .map_err(|e| format!("video cache ownership: {e}"))?;
            owner
                .write_all(identity.as_bytes())
                .and_then(|()| owner.sync_all())
                .map_err(|e| format!("video cache ownership: {e}"))?;
            fs::create_dir(&clips_dir).map_err(|e| format!("reserve video clips: {e}"))?;
            crate::media::video::segment::progress::initialize(
                &crate::media::video::segment::progress::VideoConfig {
                    path: path(&checkpoint)?,
                    scale_ratio: 0,
                    denoise_level: 0,
                    custom_enabled: false,
                    custom_height: 0,
                    custom_width: 0,
                    engine: String::new(),
                    segmented: true,
                    clips_path: path(&clips_dir)?,
                    clips_name: "clips".into(),
                    interpolation: true,
                    fps_multiple: i32::try_from(settings.fps_multiple)
                        .map_err(|_| "interpolation multiplier too large")?,
                },
            )?;
        }
        Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {
            if !fs::symlink_metadata(&root)
                .map_err(|e| format!("video cache: {e}"))?
                .file_type()
                .is_dir()
                || fs::read(root.join(".owner"))
                    .map_err(|e| format!("video cache ownership: {e}"))?
                    != identity.as_bytes()
                || !fs::symlink_metadata(&clips_dir)
                    .map_err(|e| format!("video clip cache: {e}"))?
                    .file_type()
                    .is_dir()
            {
                return Err("video segment cache ownership is unconfirmed".into());
            }
        }
        Err(error) => return Err(format!("reserve video segment cache: {error}")),
    }
    let bytes = fs::read(&checkpoint).map_err(|e| format!("video checkpoint: {e}"))?;
    let config = crate::state::settings::qt_ini::parse(&bytes, true)
        .map_err(|e| format!("video checkpoint: {e}"))?;
    let flag = |key: &str| -> Result<bool, String> {
        match config.get(key) {
            None => Ok(false),
            Some(crate::state::settings::qt_ini::IniValue::String(value))
                if value == "true" || value == "1" =>
            {
                Ok(true)
            }
            Some(crate::state::settings::qt_ini::IniValue::String(value))
                if value == "false" || value == "0" || value.is_empty() =>
            {
                Ok(false)
            }
            _ => Err(format!("invalid video checkpoint {key}")),
        }
    };
    let eof_complete = flag("Progress/EofComplete")?;
    let resumed_eof = flag("Progress/EofSplit")?;
    let resumed_prepared = flag("Progress/PreparedSplit")?;
    if let Some(value) = config.get("Progress/TotalDuration") {
        let saved = match value {
            crate::state::settings::qt_ini::IniValue::String(value) => value.parse::<u32>().ok(),
            _ => None,
        }
        .filter(|value| *value > 0)
        .ok_or("invalid saved video duration")?;
        duration = duration.max(saved);
    }
    let duration_i32 = i32::try_from(duration).map_err(|_| "video duration too large")?;
    let state = crate::media::video::orchestration::next(
        &crate::media::video::orchestration::SegmentRequest {
            path: path(&checkpoint)?,
            duration: duration_i32,
            segment_duration: segment_length,
        },
    )?;
    let mut start = state["start_time"]
        .as_i64()
        .and_then(|n| u32::try_from(n).ok())
        .ok_or("invalid video segment checkpoint")?;
    let last = state["last_clip"]
        .as_i64()
        .and_then(|n| i32::try_from(n).ok())
        .filter(|n| *n >= -1)
        .ok_or("invalid video clip checkpoint")?;
    let resumed_duration = state["old_duration"]
        .as_i64()
        .and_then(|n| u32::try_from(n).ok())
        .filter(|n| *n > 0);
    let resumed_split = state["split_complete"]
        .as_bool()
        .ok_or("invalid video split checkpoint")?;
    if ((resumed_eof || resumed_prepared) && !resumed_split)
        || (eof_complete && (resumed_eof || resumed_split))
    {
        return Err("invalid video EOF checkpoint".into());
    }
    let mut clips = Vec::new();
    for number in 0..=last {
        let clip = clips_dir.join(format!("{number}.mp4"));
        let metadata =
            fs::symlink_metadata(&clip).map_err(|e| format!("cached video clip: {e}"))?;
        if !metadata.file_type().is_file() || metadata.len() == 0 {
            return Err("cached video clip is invalid".into());
        }
        clips.push(path(&clip)?);
    }
    if eof_complete {
        if clips.is_empty() {
            return Err("video frame extraction produced no frames".into());
        }
        return Ok(clips);
    }
    loop {
        if cancel.is_cancelled() {
            return Err("video processing cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("video processing timed out".into());
        }
        let at_bound = start >= duration;
        if at_bound {
            duration = start.checked_add(1).ok_or("video duration overflow")?;
            i32::try_from(duration).map_err(|_| "video duration too large")?;
        }
        let mut part_length = if clips.len() == (last + 1) as usize {
            resumed_duration.unwrap_or(length.min(duration - start))
        } else {
            length.min(duration - start)
        };
        let continuing = clips.len() == (last + 1) as usize;
        let mut eof = if continuing && resumed_split {
            resumed_eof
        } else {
            at_bound
                || start
                    .checked_add(part_length)
                    .ok_or("video segment overflow")?
                    >= duration
        };
        let prepared = loop {
            if cancel.is_cancelled() {
                return Err("video processing cancelled".into());
            }
            if Instant::now() >= deadline {
                return Err("video processing timed out".into());
            }
            if eof {
                progress.segment_indeterminate()?;
            } else {
                progress.segment_context(start, part_length, duration)?;
            }
            let (prepared, prepared_split) = if !eof
                && start == 0
                && part_length == first_duration
                && !(continuing && resumed_split && resumed_prepared)
            {
                (first.clone(), false)
            } else {
                let c = &job.conversion;
                let prepared_split = if continuing && resumed_split {
                    resumed_prepared
                } else {
                    true
                };
                let suffix = if prepared_split { "-prepared" } else { "" };
                let segment_cache = if eof {
                    cache.join(format!("segment-{start}-eof{suffix}"))
                } else {
                    cache.join(format!("segment-{start}-{part_length}{suffix}"))
                };
                let preparation_duration = match fs::read(segment_cache.join(".image2x-owner")) {
                    Ok(bytes) => {
                        let owner: Value = serde_json::from_slice(&bytes)
                            .map_err(|e| format!("video cache identity: {e}"))?;
                        owner["segment_duration"]
                            .as_i64()
                            .and_then(|v| i32::try_from(v).ok())
                            .filter(|v| *v > 0)
                            .ok_or("invalid video cache segment duration")?
                    }
                    Err(error) if error.kind() == std::io::ErrorKind::NotFound => segment_length,
                    Err(error) => return Err(format!("video cache identity: {error}")),
                };
                let prepared_input = if prepared_split {
                    Some((
                        Path::new(
                            first_value["prepared"]["input_path"]
                                .as_str()
                                .ok_or("prepared video is unavailable")?,
                        ),
                        identity,
                    ))
                } else {
                    None
                };
                (
                    crate::media::video::prepare::job::run_scoped_segment(
                        &crate::media::video::prepare::job::Request {
                            input_path: path(snapshot)?,
                            segment_enabled: true,
                            segment_duration: preparation_duration,
                            timeout_ms: job.timeout_ms,
                            settings: None,
                            progress: false,
                            media: Some(crate::media::video::prepare::media::MediaSettings {
                                workspace: path(&segment_cache)?,
                                cache_key: identity.to_owned(),
                                conversion: crate::media::video::prepare::media::Conversion {
                                    enabled: c.enabled,
                                    ignore_frame_rate_mode: c.ignore_frame_rate_mode,
                                    video_copy: c.video_copy,
                                    audio_copy: c.audio_copy,
                                    video_bitrate_kbps: c.video_bitrate_kbps,
                                    audio_bitrate_kbps: c.audio_bitrate_kbps,
                                    extra_options: c.extra_options.clone(),
                                },
                                start_seconds: Some(start),
                                duration_seconds: if eof { None } else { Some(part_length) },
                            }),
                        },
                        deadline,
                        cancel,
                        progress,
                        &crate::media::video::prepare::job::Source {
                            original_source: Some(source),
                            prepared_input,
                            reuse_cache: reuse,
                            protect_split: continuing && resumed_split,
                        },
                    )?,
                    prepared_split,
                )
            };
            if prepared.value()["cache_reuse"].as_bool() != Some(reuse) {
                return Err("video segment preparation cache policy was not confirmed".into());
            }
            if let Some(new_duration) =
                container_duration(&prepared.value()["prepared"]["input_duration"])?
            {
                duration = duration.max(new_duration);
            }
            match prepared {
                crate::media::video::prepare::job::SegmentPreparation::Frames(value) => {
                    break Some((value, prepared_split))
                }
                crate::media::video::prepare::job::SegmentPreparation::Empty(_) => {
                    if continuing && resumed_split {
                        return Err("saved video segment split could not be resumed".into());
                    }
                    if eof {
                        break None;
                    }
                    let remaining = duration
                        .checked_sub(start)
                        .and_then(|v| v.checked_sub(part_length))
                        .ok_or("video segment exceeds planned duration")?;
                    if remaining == 0 {
                        eof = true;
                        continue;
                    }
                    part_length = part_length
                        .checked_add(length.min(remaining))
                        .ok_or("video segment duration overflow")?;
                    eof = start
                        .checked_add(part_length)
                        .ok_or("video segment overflow")?
                        >= duration;
                }
            }
        };
        let Some((prepared, prepared_split)) = prepared else {
            if clips.is_empty() {
                return Err("video frame extraction produced no frames".into());
            }
            if Instant::now() >= deadline {
                return Err("video processing timed out".into());
            }
            cancel.run_if_active(|| {
                if Instant::now() >= deadline {
                    return Err("video processing timed out".into());
                }
                crate::media::video::segment::progress::write_eof(
                    &crate::media::video::segment::progress::Progress {
                        path: path(&checkpoint)?,
                        start_time: i32::try_from(start).map_err(|_| "video start too large")?,
                        split_complete: false,
                        scale_complete: false,
                        old_segment_duration: -1,
                        last_video_clip: i32::try_from(clips.len())
                            .map_err(|_| "too many video clips")?
                            - 1,
                    },
                    i32::try_from(duration).map_err(|_| "video duration too large")?,
                    false,
                    true,
                    false,
                )
            })?;
            break;
        };
        let data = &prepared["prepared"];
        if continuing && resumed_split && data["resumed"].as_bool() != Some(true) {
            return Err("saved video segment split could not be resumed".into());
        }
        let segment_fps = data["fps"]
            .as_str()
            .ok_or("video segment frame rate unavailable")?;
        if crate::media::video::upscale::job::interpolated_fps(segment_fps, settings.fps_multiple)?
            != fps
        {
            return Err("video segment frame rate changed".into());
        }
        if Instant::now() >= deadline {
            return Err("video processing timed out".into());
        }
        cancel.run_if_active(|| {
            crate::media::video::segment::progress::write_eof(
                &crate::media::video::segment::progress::Progress {
                    path: path(&checkpoint)?,
                    start_time: i32::try_from(start).map_err(|_| "video start too large")?,
                    split_complete: true,
                    scale_complete: true,
                    old_segment_duration: i32::try_from(part_length)
                        .map_err(|_| "video segment too large")?,
                    last_video_clip: i32::try_from(clips.len())
                        .map_err(|_| "too many video clips")?
                        - 1,
                },
                i32::try_from(duration).map_err(|_| "video duration too large")?,
                eof,
                false,
                prepared_split,
            )
        })?;
        let frames = Path::new(
            data["frame_directory"]
                .as_str()
                .ok_or("video segment frames unavailable")?,
        );
        let segment_work = work.join(format!("interpolation-segment-{}", clips.len()));
        fs::create_dir(&segment_work).map_err(|e| format!("reserve interpolation segment: {e}"))?;
        // The workflow reaps its process before returning; failures preserve the workspace.
        let output =
            crate::engines::frame::workflow::run(crate::engines::frame::workflow::RunRequest {
                application,
                settings,
                input: frames,
                workspace: &segment_work,
                deadline,
                cancel,
                progress,
                reduced_threads: interpolation_state,
            })
            .map_err(|error| match error {
                crate::engines::frame::workflow::Error::Engine(error)
                | crate::engines::frame::workflow::Error::Fatal(error) => error,
            })?;
        if eof {
            progress.segment_indeterminate()?;
        } else {
            progress.segment(start, part_length, duration, false)?;
        }
        let clip = clips_dir.join(format!("{}.mp4", clips.len()));
        let staged_clip = segment_work.join("clip.mp4");
        crate::media::video::media::run_scoped(
            &crate::media::video::media::VideoMediaRequest::AssembleFrames {
                frame_directory: path(&output.frames)?,
                output_path: path(&staged_clip)?,
                audio_path: None,
                denoise_level: None,
                fps: fps.to_owned(),
                digits: output.digits,
                options: options.to_vec(),
                timeout_ms: job.timeout_ms,
            },
            deadline,
            cancel,
        )?;
        if fs::metadata(&staged_clip)
            .map_err(|e| format!("video segment clip: {e}"))?
            .len()
            == 0
        {
            return Err("video segment clip is empty".into());
        }
        let (temporary, mut output) = loop {
            let temporary = clips_dir.join(format!(
                ".clip-{}-{}.tmp",
                std::process::id(),
                NEXT_CLIP.fetch_add(1, Ordering::Relaxed)
            ));
            match OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&temporary)
            {
                Ok(file) => break (temporary, file),
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(format!("reserve video clip: {error}")),
            }
        };
        let copied = (|| -> Result<(), String> {
            let mut input =
                fs::File::open(&staged_clip).map_err(|e| format!("video clip staging: {e}"))?;
            let mut buffer = [0u8; 65536];
            loop {
                if cancel.is_cancelled() {
                    return Err("video processing cancelled".into());
                }
                let count = input
                    .read(&mut buffer)
                    .map_err(|e| format!("read video clip: {e}"))?;
                if count == 0 {
                    break;
                }
                output
                    .write_all(&buffer[..count])
                    .map_err(|e| format!("write video clip: {e}"))?;
            }
            output
                .sync_all()
                .map_err(|e| format!("sync video clip: {e}"))
        })();
        drop(output);
        if let Err(error) = copied {
            let _ = fs::remove_file(&temporary);
            return Err(error);
        }
        if !job.keep_cache {
            if let Err(error) = fs::remove_dir_all(&segment_work) {
                let _ = fs::remove_file(&temporary);
                return Err(format!("video segment workspace retained: {error}"));
            }
        }
        let published = cancel.run_if_active(|| {
            if Instant::now() >= deadline {
                return Err("video processing timed out".into());
            }
            match fs::symlink_metadata(&clip) {
                Ok(metadata) if metadata.file_type().is_file() => {}
                Ok(_) => return Err("unfinished video clip is not a regular file".into()),
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
                Err(error) => return Err(format!("video clip inspection: {error}")),
            }
            fs::rename(&temporary, &clip).map_err(|e| format!("publish video clip: {e}"))?;
            if eof {
                crate::media::video::segment::progress::write_eof(
                    &crate::media::video::segment::progress::Progress {
                        path: path(&checkpoint)?,
                        start_time: i32::try_from(start).map_err(|_| "video start too large")?,
                        split_complete: false,
                        scale_complete: false,
                        old_segment_duration: -1,
                        last_video_clip: i32::try_from(clips.len())
                            .map_err(|_| "too many video clips")?,
                    },
                    i32::try_from(duration).map_err(|_| "video duration too large")?,
                    false,
                    true,
                    false,
                )
            } else {
                let next = start
                    .checked_add(part_length)
                    .ok_or("video segment time overflow")?;
                crate::media::video::segment::progress::write_eof(
                    &crate::media::video::segment::progress::Progress {
                        path: path(&checkpoint)?,
                        start_time: i32::try_from(next).map_err(|_| "video start too large")?,
                        split_complete: false,
                        scale_complete: false,
                        old_segment_duration: -1,
                        last_video_clip: i32::try_from(clips.len())
                            .map_err(|_| "too many video clips")?,
                    },
                    i32::try_from(duration).map_err(|_| "video duration too large")?,
                    false,
                    false,
                    false,
                )
            }
        });
        if published.is_err() {
            let _ = fs::remove_file(&temporary);
        }
        published?;
        clips.push(path(&clip)?);
        if !eof {
            progress.segment(start, part_length, duration, true)?;
        }
        if eof {
            break;
        }
        start = start
            .checked_add(part_length)
            .ok_or("video segment position overflow")?;
    }
    Ok(clips)
}
