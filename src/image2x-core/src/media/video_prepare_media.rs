//! Owned, resumable media preparation within a coordinator's lifetime.

use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
#[cfg(unix)]
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::time::{Instant, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

use crate::ipc::frame_cancel::Cancellation;
use crate::media::video_media::{self, VideoMediaRequest};
use crate::media::video_prepare::Request;
use crate::media::video_prepare_recovery::{present, preserve};

#[derive(Debug, Deserialize, Serialize)]
pub struct Conversion {
    pub enabled: bool,
    pub ignore_frame_rate_mode: bool,
    pub video_copy: bool,
    pub audio_copy: bool,
    pub video_bitrate_kbps: i32,
    pub audio_bitrate_kbps: i32,
    pub extra_options: Vec<String>,
}

#[derive(Debug, Deserialize, Serialize)]
pub struct MediaSettings {
    pub workspace: String,
    /// The coordinator includes its complete engine and output settings here.
    pub cache_key: String,
    pub conversion: Conversion,
    pub start_seconds: Option<u32>,
    pub duration_seconds: Option<u32>,
}

struct Lease {
    path: PathBuf,
    retain: bool,
}

impl Drop for Lease {
    fn drop(&mut self) {
        // This lock spans media children; it is retained if child cleanup is
        // unconfirmed, so a later job cannot reuse files still being written.
        if !self.retain {
            let _ = fs::remove_dir(&self.path);
        }
    }
}

fn path(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "video path is not UTF-8".into())
}

fn marker(path: &Path, cancel: &Cancellation) -> Result<(), String> {
    cancel.run_if_active(|| {
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(path)
            .map_err(|e| format!("video cache marker: {e}"))?;
        file.write_all(b"complete\n")
            .and_then(|_| file.sync_all())
            .map_err(|e| format!("video cache marker: {e}"))
    })
}

fn finished_file(
    root: &Path,
    file: &Path,
    done: &Path,
    recovered: &mut Vec<PathBuf>,
) -> Result<bool, String> {
    let valid_marker = fs::symlink_metadata(done)
        .ok()
        .is_some_and(|m| m.file_type().is_file())
        && fs::read(done).ok().as_deref() == Some(b"complete\n");
    let valid_file = fs::symlink_metadata(file)
        .ok()
        .is_some_and(|m| m.file_type().is_file() && m.len() > 0);
    if valid_marker && valid_file {
        return Ok(true);
    }
    if let Some(path) = preserve(root, &[file, done])? {
        recovered.push(path);
    }
    Ok(false)
}

fn conversion_options(settings: &Conversion, vfr: bool, metadata: &Value) -> Vec<String> {
    let mut options = Vec::new();
    let vfr = vfr && !(settings.enabled && settings.ignore_frame_rate_mode);
    if !(settings.enabled && settings.ignore_frame_rate_mode) {
        options.extend(["-vsync".into(), "1".into()]);
    }
    let custom_bitrate =
        settings.enabled && settings.video_bitrate_kbps > 0 && settings.audio_bitrate_kbps > 0;
    if settings.enabled && settings.video_copy && !vfr {
        options.extend(["-vcodec".into(), "copy".into()]);
    } else if custom_bitrate {
        options.extend(["-b:v".into(), format!("{}k", settings.video_bitrate_kbps)]);
    }
    if settings.enabled && settings.audio_copy && !vfr {
        options.extend(["-acodec".into(), "copy".into()]);
    } else if custom_bitrate {
        options.extend(["-b:a".into(), format!("{}k", settings.audio_bitrate_kbps)]);
    }
    if !custom_bitrate {
        let video = metadata["video_bitrate"].as_str().unwrap_or("");
        let format = metadata["format_bitrate"].as_str().unwrap_or("");
        let (flag, value) = if video.parse::<u64>().unwrap_or(0) > 0 {
            ("-b:v", video)
        } else {
            ("-b", format)
        };
        if value.parse::<u64>().unwrap_or(0) > 0 {
            options.extend([flag.into(), value.into()]);
        }
    }
    if settings.enabled {
        options.extend(settings.extra_options.iter().cloned());
    }
    options
}

fn legacy_identity_matches(
    root: &Path,
    existing: &Value,
    identity: &Value,
    source_size: u64,
    key: &str,
) -> bool {
    if existing.get("identity_version").is_some()
        || existing["size"].as_u64() != Some(source_size)
        || existing["settings"] != identity["settings"]
        || existing["upscale"] != identity["upscale"]
        || existing["segment_enabled"] != identity["segment_enabled"]
        || existing["segment_duration"] != identity["segment_duration"]
    {
        return false;
    }
    // A prior snapshot path is not proof of source identity. Only the
    // coordinator's completed content attestation authorizes its reuse.
    [Some(root), root.parent()]
        .into_iter()
        .flatten()
        .any(|directory| {
            let proof = directory.join(".image2x-source-sha256");
            let owner = directory.join(".image2x-owner");
            let proof_valid = fs::symlink_metadata(&proof).is_ok_and(|m| m.file_type().is_file())
                && fs::read(&proof).is_ok_and(|bytes| bytes == key.as_bytes());
            let owner_valid = fs::symlink_metadata(&owner).is_ok_and(|m| m.file_type().is_file())
                && fs::read(&owner)
                    .ok()
                    .and_then(|bytes| serde_json::from_slice::<Value>(&bytes).ok())
                    .is_some_and(|value| value["settings"]["cache_key"].as_str() == Some(key));
            proof_valid && owner_valid
        })
}

fn owned_workspace(
    request: &Request,
    media: &MediaSettings,
    source: &Path,
    original_source: Option<&Path>,
    reuse_cache: bool,
    prepared_identity: Option<&str>,
) -> Result<PathBuf, String> {
    if media.cache_key.is_empty() {
        return Err("video cache settings identity is missing".into());
    }
    let requested = Path::new(&media.workspace);
    let parent = requested
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let parent = fs::canonicalize(parent).map_err(|e| format!("video cache parent: {e}"))?;
    let root = parent.join(
        requested
            .file_name()
            .ok_or("video cache filename is missing")?,
    );
    let original = original_source
        .map(fs::canonicalize)
        .transpose()
        .map_err(|e| format!("original video source: {e}"))?;
    if source.starts_with(&root)
        || original
            .as_ref()
            .is_some_and(|source| source.starts_with(&root))
    {
        return Err("video source overlaps the preparation workspace".into());
    }
    let metadata = fs::metadata(source).map_err(|e| format!("video source: {e}"))?;
    let content_identity = original_source.is_some() && reuse_cache;
    let mut identity = if content_identity {
        let original = original
            .as_ref()
            .ok_or("original video source is missing")?;
        json!({"identity_version": "content-v1", "source": path(original)?,
            "settings": media, "upscale": request.settings, "segment_enabled": request.segment_enabled,
            "segment_duration": request.segment_duration})
    } else {
        let modified = metadata
            .modified()
            .map_err(|e| format!("video source timestamp: {e}"))?
            .duration_since(UNIX_EPOCH)
            .map_err(|e| format!("video source timestamp: {e}"))?
            .as_nanos();
        json!({"source": path(source)?, "size": metadata.len(),
            "modified_ns": modified.to_string(), "settings": media, "upscale": request.settings,
            "segment_enabled": request.segment_enabled, "segment_duration": request.segment_duration})
    };
    if let Some(prepared_identity) = prepared_identity {
        identity["prepared_input"] = json!(prepared_identity);
    }
    let mut builder = fs::DirBuilder::new();
    #[cfg(unix)]
    builder.mode(0o700);
    match builder.create(&root) {
        Ok(()) => {
            let owner = root.join(".image2x-owner");
            let mut file = OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&owner)
                .map_err(|e| {
                    format!("video cache ownership retained at {}: {e}", root.display())
                })?;
            serde_json::to_writer(&mut file, &identity)
                .map_err(|e| format!("video cache identity: {e}"))?;
            file.sync_all()
                .map_err(|e| format!("video cache identity: {e}"))?;
        }
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
            if !reuse_cache {
                return Err(format!(
                    "fresh video cache already exists and was preserved at {}",
                    root.display()
                ));
            }
            if !fs::symlink_metadata(&root)
                .map_err(|e| e.to_string())?
                .file_type()
                .is_dir()
            {
                return Err("video cache is not an owned directory".into());
            }
            let owner = root.join(".image2x-owner");
            if !fs::symlink_metadata(&owner)
                .map_err(|e| format!("video cache ownership: {e}"))?
                .file_type()
                .is_file()
            {
                return Err("video cache ownership is unconfirmed".into());
            }
            let existing: Value =
                serde_json::from_slice(&fs::read(&owner).map_err(|e| e.to_string())?)
                    .map_err(|e| format!("video cache identity: {e}"))?;
            if existing != identity
                && !(prepared_identity.is_none()
                    && content_identity
                    && legacy_identity_matches(
                        &root,
                        &existing,
                        &identity,
                        metadata.len(),
                        &media.cache_key,
                    ))
            {
                return Err("video cache belongs to another source or settings".into());
            }
        }
        Err(e) => return Err(format!("video cache reservation: {e}")),
    }
    Ok(root)
}

fn has_audio(
    input: &Path,
    cwd: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<bool, String> {
    let args = vec![
        "-v".into(),
        "error".into(),
        "-select_streams".into(),
        "a:0".into(),
        "-show_entries".into(),
        "stream=index".into(),
        "-of".into(),
        "json".into(),
        "-i".into(),
        path(input)?,
    ];
    let output = video_media::execute("ffprobe", &args, cwd, deadline, cancel)?;
    let data: Value = serde_json::from_str(&output).map_err(|e| format!("audio metadata: {e}"))?;
    Ok(!data["streams"]
        .as_array()
        .ok_or("audio streams are unavailable")?
        .is_empty())
}

fn frame_count(folder: &Path, digits: usize, allow_empty: bool) -> Result<usize, String> {
    if !fs::symlink_metadata(folder)
        .map_err(|e| format!("video frames: {e}"))?
        .file_type()
        .is_dir()
    {
        return Err("video frame cache is not a directory".into());
    }
    let entries = fs::read_dir(folder)
        .map_err(|e| format!("video frames: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("video frames: {e}"))?;
    if entries.is_empty() && !allow_empty {
        return Err("video frame extraction produced no frames".into());
    }
    for index in 0..entries.len() {
        let name = format!("{:0width$}.png", index + 1, width = digits);
        let file = folder.join(name);
        if !fs::symlink_metadata(&file)
            .map_err(|e| format!("video frame: {e}"))?
            .file_type()
            .is_file()
            || fs::metadata(&file).map_err(|e| e.to_string())?.len() == 0
        {
            return Err("video frame cache is incomplete or contains unexpected files".into());
        }
        let mut signature = [0; 8];
        fs::File::open(&file)
            .and_then(|mut file| file.read_exact(&mut signature))
            .map_err(|e| format!("video frame: {e}"))?;
        if signature != *b"\x89PNG\r\n\x1a\n" {
            return Err("video frame cache contains an invalid PNG".into());
        }
    }
    Ok(entries.len())
}

/// Inspect a saved split without modifying its files.
pub(crate) fn validate_saved_split(folder: &Path) -> Result<(), String> {
    let marker = folder
        .parent()
        .ok_or("saved video frame parent missing")?
        .join("frames.done");
    if !fs::symlink_metadata(&marker).is_ok_and(|m| m.file_type().is_file())
        || fs::read(&marker).map_err(|e| format!("saved video split marker: {e}"))? != b"complete\n"
    {
        return Err("saved video split is incomplete".into());
    }
    let name = fs::read_dir(folder)
        .map_err(|e| format!("saved video frames: {e}"))?
        .next()
        .ok_or("saved video split is empty")?
        .map_err(|e| format!("saved video frames: {e}"))?
        .file_name();
    let stem = Path::new(&name)
        .file_stem()
        .and_then(|v| v.to_str())
        .ok_or("invalid saved video frame name")?;
    frame_count(folder, stem.len(), false).map(|_| ())
}

/// Everything the caller already knows about one preparation attempt.
#[derive(Clone, Copy)]
pub(crate) struct Input<'a> {
    pub request: &'a Request,
    pub media: &'a MediaSettings,
    pub metadata: &'a Value,
    pub variable_frame_rate: bool,
    pub legacy: Option<&'a Path>,
    pub legacy_configuration: &'a Path,
    pub original_source: Option<&'a Path>,
    pub prepared_input: Option<(&'a Path, &'a str)>,
}

/// The coordinator's deadline, cancellation and reuse policy for that attempt.
#[derive(Clone, Copy)]
pub(crate) struct Scope<'a> {
    pub deadline: Instant,
    pub cancel: &'a Cancellation,
    pub progress: Option<&'a crate::media::video_job_progress::Lease>,
    pub reuse_cache: bool,
    pub allow_empty: bool,
    pub protect_split: bool,
}

pub(crate) fn run(inputs: &Input<'_>, scope: &Scope<'_>) -> Result<Value, String> {
    let Input {
        request,
        media,
        metadata,
        variable_frame_rate: vfr,
        legacy,
        legacy_configuration,
        original_source,
        prepared_input,
    } = *inputs;
    let Scope {
        deadline,
        cancel,
        progress,
        reuse_cache,
        allow_empty,
        protect_split,
    } = *scope;
    if !matches!(
        (media.start_seconds, media.duration_seconds),
        (None, None) | (Some(_), Some(1..))
    ) && !(allow_empty && media.start_seconds.is_some() && media.duration_seconds.is_none())
    {
        return Err("invalid video segment bounds".into());
    }
    let source = video_media::canonical_file(&request.input_path)?;
    let workspace = owned_workspace(
        request,
        media,
        &source,
        original_source,
        reuse_cache,
        prepared_input.map(|(_, identity)| identity),
    )?;
    let lock = workspace.join(".image2x-preparing");
    fs::create_dir(&lock).map_err(|e| {
        format!(
            "video cache is busy or recovery is required at {}: {e}",
            lock.display()
        )
    })?;
    let mut lease = Lease {
        path: lock,
        retain: false,
    };
    let mut recovered = Vec::new();
    let mut warnings = Vec::new();
    let outcome = (|| -> Result<Value, String> {
        let is_mp4 = source
            .extension()
            .is_some_and(|ext| ext.eq_ignore_ascii_case("mp4"));
        let input = if let Some((input, _)) = prepared_input {
            video_media::canonical_file(path(input)?.as_str())?
        } else if is_mp4 && !vfr {
            source.clone()
        } else {
            if let Some(progress) = progress {
                progress.stage("converting")?;
            }
            let output = workspace.join("converted.mp4");
            let done = workspace.join("converted.done");
            if !finished_file(&workspace, &output, &done, &mut recovered)? {
                let explicit = media.conversion.enabled
                    && media.conversion.video_bitrate_kbps > 0
                    && media.conversion.audio_bitrate_kbps > 0;
                let bitrate_available = ["video_bitrate", "format_bitrate"].iter().any(|key| {
                    metadata[*key]
                        .as_str()
                        .and_then(|value| value.parse::<u64>().ok())
                        .is_some_and(|value| value > 0)
                });
                if !explicit && !bitrate_available {
                    warnings.push(
                        "Unable to read the source bitrate; FFmpeg will choose one.".to_owned(),
                    );
                }
                video_media::run_scoped(
                    &VideoMediaRequest::Convert {
                        input_path: path(&source)?,
                        output_path: path(&output)?,
                        options: conversion_options(&media.conversion, vfr, metadata),
                        timeout_ms: 1,
                    },
                    deadline,
                    cancel,
                )?;
                if fs::metadata(&output)
                    .map_err(|e| format!("converted video: {e}"))?
                    .len()
                    == 0
                {
                    return Err("converted video is empty".into());
                }
                marker(&done, cancel)?;
            }
            output
        };
        let details = video_media::probe(&path(&input)?, deadline, cancel)?;
        let rate = details["avg_frame_rate"].as_str().unwrap_or("");
        let fps = match rate.split_once('/') {
            Some((a, b))
                if a.parse::<f64>().unwrap_or(0.0) > 0.0
                    && b.parse::<f64>().unwrap_or(0.0) > 0.0 =>
            {
                rate.to_owned()
            }
            _ => "0.0".into(),
        };
        let count = details["frame_count"]
            .as_str()
            .and_then(|s| s.parse::<u64>().ok())
            .filter(|n| *n > 0)
            .ok_or("video frame count is unavailable")?;
        let digits = count.to_string().len();
        let audio = workspace.join("audio.wav");
        let audio_done = workspace.join("audio.done");
        if prepared_input.is_none() {
            if let Some(progress) = progress {
                progress.stage("audio")?;
            }
        }
        let mut audio_available = if prepared_input.is_some() {
            false
        } else {
            has_audio(&input, &workspace, deadline, cancel)?
        };
        if audio_available && !finished_file(&workspace, &audio, &audio_done, &mut recovered)? {
            let extraction = video_media::run_scoped(
                &VideoMediaRequest::ExtractAudio {
                    input_path: path(&input)?,
                    output_path: path(&audio)?,
                    timeout_ms: 1,
                },
                deadline,
                cancel,
            )
            .and_then(|_| {
                if fs::metadata(&audio)
                    .map_err(|e| format!("extracted audio: {e}"))?
                    .len()
                    == 0
                {
                    Err("extracted audio is empty".into())
                } else {
                    Ok(())
                }
            });
            match extraction {
                Ok(()) => marker(&audio_done, cancel)?,
                Err(error)
                    if cancel.is_cancelled()
                        || Instant::now() >= deadline
                        || error.contains("process cleanup unconfirmed") =>
                {
                    return Err(error)
                }
                Err(error) => {
                    warnings.push(format!(
                        "Audio extraction failed; continuing without audio: {error}"
                    ));
                    if let Some(path) = preserve(&workspace, &[&audio, &audio_done])? {
                        recovered.push(path);
                    }
                    audio_available = false;
                }
            }
        }
        let frames = workspace.join("frames");
        let frames_done = workspace.join("frames.done");
        if let Some(progress) = progress {
            progress.extraction(
                &frames,
                if media.start_seconds.is_none() {
                    count
                } else {
                    0
                },
            )?;
        }
        let completed = fs::symlink_metadata(&frames_done)
            .ok()
            .is_some_and(|m| m.file_type().is_file())
            && fs::read(&frames_done).ok().as_deref() == Some(b"complete\n")
            && frame_count(&frames, digits, false).is_ok();
        if protect_split && !completed {
            return Err("saved video split is incompatible or incomplete".into());
        }
        let mut adopted = false;
        let resumed = if completed {
            true
        } else {
            let empty_staging = if allow_empty
                && !present(&frames_done)?
                && fs::symlink_metadata(&frames).is_ok_and(|m| m.file_type().is_dir())
            {
                match fs::read_dir(&frames)
                    .map_err(|e| format!("video frames: {e}"))?
                    .next()
                {
                    None => true,
                    Some(Ok(_)) => false,
                    Some(Err(error)) => return Err(format!("video frames: {error}")),
                }
            } else {
                false
            };
            if !empty_staging && (present(&frames)? || present(&frames_done)?) {
                if let Some(path) = preserve(&workspace, &[&frames, &frames_done])? {
                    recovered.push(path);
                }
            }
            if let Some(legacy) = legacy.filter(|_| is_mp4 && !vfr && media.start_seconds.is_none())
            {
                adopted = crate::media::video_prepare_legacy::copy_frames(
                    legacy,
                    legacy_configuration,
                    &frames,
                    &source,
                    metadata,
                    digits,
                    cancel,
                )?;
            }
            if !adopted && !empty_staging {
                fs::create_dir(&frames).map_err(|e| format!("reserve video frames: {e}"))?;
            }
            if !adopted {
                video_media::run_scoped(
                    &VideoMediaRequest::ExtractFrames {
                        input_path: path(&input)?,
                        output_directory: path(&frames)?,
                        fps: fps.clone(),
                        digits: u32::try_from(digits)
                            .map_err(|_| "invalid frame filename width")?,
                        start_seconds: media.start_seconds,
                        duration_seconds: media.duration_seconds,
                        timeout_ms: 1,
                    },
                    deadline,
                    cancel,
                )?;
            }
            if frame_count(&frames, digits, allow_empty)? > 0 {
                marker(&frames_done, cancel)?;
            }
            false
        };
        let extracted = frame_count(&frames, digits, allow_empty)?;
        if let Some(progress) = progress {
            progress.frames_done(extracted as u64)?;
        }
        if !recovered.is_empty() {
            warnings.push(format!(
                "Video recovery data retained at {}",
                recovered
                    .iter()
                    .map(|path| path.display().to_string())
                    .collect::<Vec<_>>()
                    .join(", ")
            ));
        }
        let mut result = json!({"workspace": path(&workspace)?, "input_path": path(&input)?,
            "audio_path": if audio_available { Some(path(&audio)?) } else { None },
            "audio_warning": if warnings.is_empty() { None } else { Some(warnings.join("\n")) },
            "frame_directory": path(&frames)?, "frame_count": extracted,
            "fps": fps, "digits": digits, "resumed": resumed,
            "legacy_adopted": adopted, "recovered": recovered});
        if allow_empty {
            result["input_duration"] = details["duration"].clone();
        }
        Ok(result)
    })();
    if outcome
        .as_ref()
        .err()
        .is_some_and(|e| e.contains("process cleanup unconfirmed"))
    {
        lease.retain = true;
    }
    outcome.map_err(|error| {
        if !recovered.is_empty() {
            warnings.push(format!(
                "Video recovery data retained at {}",
                recovered
                    .iter()
                    .map(|path| path.display().to_string())
                    .collect::<Vec<_>>()
                    .join(", ")
            ));
        }
        let detail = if warnings.is_empty() {
            String::new()
        } else {
            format!("; {}", warnings.join("; "))
        };
        format!(
            "{error}{detail}; video workspace retained at {}",
            workspace.display()
        )
    })
}
