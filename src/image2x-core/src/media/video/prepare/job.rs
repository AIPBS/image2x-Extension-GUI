//! Inspect input, legacy checkpoints and optionally prepare owned media.

use std::fs;
use std::path::Path;
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::orchestration::SegmentRequest;
use crate::media::video::policy::VideoPolicy;
use crate::state::settings::qt_ini::{self, IniMap, IniValue};

#[derive(Debug, Deserialize, Serialize)]
pub struct Settings {
    pub scale: i32,
    pub denoise: i32,
    pub custom_width: Option<i32>,
    pub custom_height: Option<i32>,
    pub engine: String,
}

#[derive(Debug, Deserialize)]
pub struct Request {
    pub input_path: String,
    pub segment_enabled: bool,
    pub segment_duration: i32,
    pub timeout_ms: u64,
    #[serde(default)]
    pub settings: Option<Settings>,
    #[serde(default)]
    pub media: Option<crate::media::video::prepare::media::MediaSettings>,
    #[serde(default)]
    pub progress: bool,
}

fn text<'a>(map: &'a IniMap, key: &str) -> Option<&'a str> {
    match map.get(key) {
        Some(IniValue::String(value)) => Some(value),
        _ => None,
    }
}

fn matches_config(map: &IniMap, settings: &Settings, segmented: bool) -> bool {
    let integer = |key: &str| text(map, key).and_then(|v| v.parse::<i32>().ok());
    let boolean = |key: &str| match text(map, key) {
        Some("true" | "1") => Some(true),
        Some("false" | "0") => Some(false),
        _ => None,
    };
    let custom = settings.custom_width.is_some();
    text(map, "VideoConfiguration/EngineName") == Some(settings.engine.as_str())
        && integer("VideoConfiguration/ScaleRatio") == Some(settings.scale)
        && integer("VideoConfiguration/DenoiseLevel") == Some(settings.denoise)
        && boolean("VideoConfiguration/CustRes_isEnabled") == Some(custom)
        && boolean("VideoConfiguration/isProcessBySegment") == Some(segmented)
        && (!custom
            || (integer("VideoConfiguration/CustRes_width") == settings.custom_width
                && integer("VideoConfiguration/CustRes_height") == settings.custom_height))
}

/// The source snapshot a run works from and how its cache may be reused.
pub(crate) struct Source<'a> {
    pub original_source: Option<&'a Path>,
    pub prepared_input: Option<(&'a Path, &'a str)>,
    pub reuse_cache: bool,
    pub protect_split: bool,
}

impl<'a> Source<'a> {
    /// A run whose source is the request path and whose split is regenerable.
    fn plain(reuse_cache: bool) -> Self {
        Self {
            original_source: None,
            prepared_input: None,
            reuse_cache,
            protect_split: false,
        }
    }
}

/// Probe and plan within the coordinator's cancellation and deadline scope.
///
/// The caller owns registration and completion; the supervised probe is reaped
/// before this returns and no cancellation lock is held while it executes.
fn run_inner(
    request: &Request,
    deadline: Instant,
    cancel: &Cancellation,
    progress: Option<&crate::media::video::job_progress::Lease>,
    source: &Source<'_>,
    allow_empty: bool,
) -> Result<Value, String> {
    let original_source = source.original_source;
    let prepared_input = source.prepared_input;
    let reuse_cache = source.reuse_cache;
    let protect_split = source.protect_split;
    if request.segment_duration <= 0 {
        return Err("invalid video segment duration".into());
    }
    if cancel.is_cancelled() || Instant::now() >= deadline {
        return Err("video preparation cancelled or timed out".into());
    }
    if let Some(settings) = &request.settings {
        if settings.engine.is_empty()
            || settings.scale <= 0
            || !matches!(
                (settings.custom_width, settings.custom_height),
                (None, None) | (Some(1..), Some(1..))
            )
        {
            return Err("invalid video preparation settings".into());
        }
    }
    if let Some(progress) = progress {
        progress.stage("inspecting")?;
    }
    let metadata = crate::media::video::media::probe(&request.input_path, deadline, cancel)?;
    let duration = metadata["duration"]
        .as_str()
        .and_then(|v| v.parse::<f64>().ok())
        .filter(|v| v.is_finite() && *v >= 0.0 && *v <= f64::from(i32::MAX));
    if request.segment_enabled && duration.is_none() {
        return Err("video duration is unavailable for segment planning".into());
    }
    let duration = duration.unwrap_or(0.0) as i32;
    let average = metadata["avg_frame_rate"].as_str().unwrap_or("");
    let nominal = metadata["r_frame_rate"].as_str().unwrap_or("");
    let variable_frame_rate = average.is_empty() || nominal.is_empty() || average != nominal;
    let segment = crate::media::video::policy::run(&VideoPolicy::Segment {
        enabled: request.segment_enabled,
        duration,
        segment_duration: request.segment_duration,
    })?["enabled"]
        .as_bool()
        .ok_or("video segment decision is unavailable")?;
    if segment {
        if let (Some(progress), Some(media)) = (progress, request.media.as_ref()) {
            if let (Some(start), Some(length)) = (media.start_seconds, media.duration_seconds) {
                let total = duration as u32;
                if start < total {
                    progress.segment_context(start, length.min(total - start), total)?;
                }
            }
        }
    }
    let naming_source = match original_source {
        Some(source) => {
            let source = source.to_str().ok_or("original video path is not UTF-8")?;
            crate::media::video::media::canonical_file(source)?;
            source
        }
        None => request.input_path.as_str(),
    };
    let names = crate::files::naming::video_names(naming_source)
        .map_err(|error| format!("video paths: {error}"))?;
    let config = names["config"]
        .as_str()
        .ok_or("video configuration path is missing")?;
    let mut cache = if reuse_cache {
        "not_inspected"
    } else {
        "reuse_disabled"
    };
    let mut checkpoint = Value::Null;
    if let Some(settings) = request.settings.as_ref().filter(|_| reuse_cache) {
        match fs::read(Path::new(config)) {
            Ok(bytes) => match qt_ini::parse(&bytes, true) {
                Ok(map) if matches_config(&map, settings, segment) => {
                    cache = "matching_legacy_configuration";
                    if segment {
                        match crate::media::video::orchestration::next(&SegmentRequest {
                            path: config.into(),
                            duration,
                            segment_duration: request.segment_duration,
                        }) {
                            Ok(value) => checkpoint = value,
                            Err(error) if error.starts_with("video checkpoint read:") => {
                                return Err(error)
                            }
                            Err(_) => cache = "configuration_changed",
                        }
                    }
                }
                _ => cache = "configuration_changed",
            },
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => cache = "missing",
            Err(error) => return Err(format!("video configuration: {error}")),
        }
    }
    let prepared = if let Some(media) = &request.media {
        let legacy = if reuse_cache
            && cache == "matching_legacy_configuration"
            && !segment
            && !variable_frame_rate
        {
            names["split"].as_str().map(Path::new)
        } else {
            None
        };
        crate::media::video::prepare::media::run(
            &crate::media::video::prepare::media::Input {
                request,
                media,
                metadata: &metadata,
                variable_frame_rate,
                legacy,
                legacy_configuration: Path::new(config),
                original_source,
                prepared_input,
            },
            &crate::media::video::prepare::media::Scope {
                deadline,
                cancel,
                progress,
                reuse_cache,
                allow_empty,
                protect_split,
            },
        )?
    } else {
        Value::Null
    };
    if cancel.is_cancelled() {
        return Err("video preparation cancelled".into());
    }
    if let Some(progress) = progress {
        progress.stage("prepared")?;
    }
    Ok(
        json!({"metadata": metadata, "names": names, "segmented": segment,
        "duration_seconds": duration, "variable_frame_rate": variable_frame_rate,
        "cache": cache, "cache_reuse": reuse_cache, "checkpoint": checkpoint, "prepared": prepared}),
    )
}

/// Prepare without progress in an existing coordinator cancellation scope.
pub(crate) fn run_scoped(
    request: &Request,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Value, String> {
    run_inner(request, deadline, cancel, None, &Source::plain(true), false)
}

/// Prepare while updating the coordinator's job-scoped progress lease.
pub(crate) fn run_scoped_with_progress(
    request: &Request,
    deadline: Instant,
    cancel: &Cancellation,
    progress: &crate::media::video::job_progress::Lease,
) -> Result<Value, String> {
    run_inner(
        request,
        deadline,
        cancel,
        Some(progress),
        &Source::plain(true),
        false,
    )
}

/// Prepare a private source snapshot with original-path naming.
///
/// When reuse is disabled, legacy checkpoints and frames are only reported,
/// never consumed. The coordinator must reserve a fresh workspace and keep
/// its snapshot alive through every child and final source comparison. When
/// reuse is enabled, the coordinator's cache key must attest source content
/// and all settings that affect preparation and scaling.
pub(crate) fn run_scoped_with_source(
    request: &Request,
    original_source: &Path,
    reuse_cache: bool,
    deadline: Instant,
    cancel: &Cancellation,
    progress: &crate::media::video::job_progress::Lease,
) -> Result<Value, String> {
    run_inner(
        request,
        deadline,
        cancel,
        Some(progress),
        &Source {
            original_source: Some(original_source),
            ..Source::plain(reuse_cache)
        },
        false,
    )
}

/// Segment extraction distinguishes a successful empty range from an error.
#[derive(Clone)]
pub(crate) enum SegmentPreparation {
    Frames(Value),
    Empty(Value),
}

impl SegmentPreparation {
    pub(crate) fn value(&self) -> &Value {
        match self {
            Self::Frames(value) | Self::Empty(value) => value,
        }
    }
}

pub(crate) fn run_scoped_segment(
    request: &Request,
    deadline: Instant,
    cancel: &Cancellation,
    progress: &crate::media::video::job_progress::Lease,
    source: &Source<'_>,
) -> Result<SegmentPreparation, String> {
    let result = run_inner(request, deadline, cancel, Some(progress), source, true)?;
    if cancel.is_cancelled() {
        return Err("video preparation cancelled".into());
    }
    if Instant::now() >= deadline {
        return Err("video preparation timed out".into());
    }
    match result["prepared"]["frame_count"].as_u64() {
        Some(0) => Ok(SegmentPreparation::Empty(result)),
        Some(_) => Ok(SegmentPreparation::Frames(result)),
        None => Err("video segment frame count unavailable".into()),
    }
}

/// Standalone protocol wrapper owns and completes its own cancellation token.
pub(crate) fn run(id: &str, request: &Request) -> Result<Value, String> {
    if request.timeout_ms == 0 {
        return Err("invalid video preparation timeout".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(request.timeout_ms))
        .ok_or("video preparation timeout is too large")?;
    let mut cancel = Cancellation::register(id)?;
    let progress = if request.progress {
        Some(crate::media::video::job_progress::Lease::register(id)?)
    } else {
        None
    };
    let result = match &progress {
        Some(progress) => run_scoped_with_progress(request, deadline, &cancel, progress)?,
        None => run_scoped(request, deadline, &cancel)?,
    };
    if cancel.complete() {
        return Err("video preparation cancelled".into());
    }
    Ok(result)
}
