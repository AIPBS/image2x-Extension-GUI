// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Per-row preparation: auto-skip, animation detection and worker choice.
//!
//! The Qt owner only reads its controls into [`Preparation`], executes the
//! worker named by [`Work`], and renders the [`Notice`] messages it receives.

use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

use serde::{Deserialize, Serialize};
use serde_json::Value;

use super::progress::{self, ProgressRequest};
use crate::image::image_media_request::ImageMediaRequest;
use crate::media::video::media::VideoMediaRequest;
use crate::state::resolution::{self, Record};

/// Worker identities the Qt owner maps back onto its single-row functions.
const IMAGE_WORKERS: [&str; 9] = [
    "waifu2x-ncnn-vulkan-image",
    "waifu2x-converter-image",
    "srmd-ncnn-vulkan-image",
    "anime4k-image",
    "waifu2x-caffe-image",
    "realsr-ncnn-vulkan-image",
    "srmd-cuda-image",
    "realesrgan-ncnn-vulkan-image",
    "realcugan-ncnn-vulkan-image",
];

/// Animation engines served without a model record.
const MODEL_FREE_ENGINES: [&str; 5] = [
    "realcugan-ncnn-vulkan",
    "waifu2x-converter",
    "anime4k",
    "waifu2x-caffe",
    "srmd-cuda",
];

/// Queue controls the Qt owner reads before the rows are dispatched.
#[derive(Clone, Debug, Default, Deserialize)]
pub struct Preparation {
    #[serde(default)]
    pub auto_skip: bool,
    #[serde(default)]
    pub video_only: bool,
    #[serde(default)]
    pub video_ratio: f64,
    #[serde(default)]
    pub video_segment: bool,
    #[serde(default)]
    pub image_engine: i32,
    #[serde(default)]
    pub video_engine: i32,
    #[serde(default)]
    pub animation_engine: String,
    #[serde(default)]
    pub animation_model: String,
}

/// A message rendered by the Qt owner in its own translations.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(tag = "code", rename_all = "snake_case")]
pub enum Notice {
    ApngUnavailable {
        engine: String,
        model: String,
        runtime_unavailable: bool,
    },
    ApngInspect,
    CustomResolutionInspect {
        detail: String,
    },
    ImageResolutionUnreadable {
        path: String,
    },
    VideoResolutionUnreadable {
        path: String,
        ratio: i32,
    },
    SourceDimensionsUnreadable {
        path: String,
    },
    TemporaryResolutionSetFailed {
        detail: String,
    },
    TemporaryResolutionRemoveFailed {
        detail: String,
    },
    UnknownImageEngine,
    VideoEngineUnavailable,
    VideoProbeFailed {
        detail: String,
    },
}

/// The row decision the driver acts on.
#[derive(Clone, Debug)]
pub(crate) enum Decision {
    Skip,
    Fail(Vec<Notice>),
    Fatal(Vec<Notice>),
    Work(Work),
}

/// The single-row worker the Qt owner must execute.
#[derive(Clone, Debug)]
pub(crate) struct Work {
    pub(crate) worker: &'static str,
    pub(crate) exclusive: bool,
    pub(crate) engine: Option<i32>,
    pub(crate) temporary: Option<Temporary>,
}

/// A temporary custom-resolution record owned by one queued row.
#[derive(Clone, Debug)]
pub(crate) struct Temporary {
    pub(crate) owner: String,
    pub(crate) fullpath: String,
}

enum AutoSkip {
    Continue,
    Skip,
    Fatal(Vec<Notice>),
}

static NEXT_PROBE: AtomicU64 = AtomicU64::new(0);

fn probe_id(kind: &str) -> String {
    format!(
        "queue-prepare-{kind}-{}-{}",
        std::process::id(),
        NEXT_PROBE.fetch_add(1, Ordering::Relaxed)
    )
}

fn i32_field(value: Option<&Value>) -> i32 {
    value
        .and_then(Value::as_i64)
        .and_then(|value| i32::try_from(value).ok())
        .unwrap_or(0)
}

fn parse_i32(text: &str) -> i32 {
    text.parse().unwrap_or(0)
}

/// Prepare one dispatched row for the worker the queue must run.
pub(crate) fn prepare(
    phase: usize,
    path: &str,
    settings: &Preparation,
    application_directory: &Path,
) -> Decision {
    match phase {
        0 => image(path, settings, application_directory),
        1 => animation(path, settings, application_directory),
        _ => video(path, settings),
    }
}

fn image(path: &str, settings: &Preparation, application_directory: &Path) -> Decision {
    match auto_skip(path, false, settings) {
        AutoSkip::Skip => return Decision::Skip,
        AutoSkip::Fatal(notices) => return Decision::Fatal(notices),
        AutoSkip::Continue => {}
    }
    match crate::media::animation::detect(Path::new(path)) {
        // Every animation entry needs a live animation backend.
        Ok(true) => return animation_job("apng-image", settings, application_directory),
        Ok(false) => {}
        Err(_) => return Decision::Fail(vec![Notice::ApngInspect]),
    }
    match image_worker(settings.image_engine) {
        Some(worker) => Decision::Work(Work {
            worker,
            exclusive: false,
            engine: None,
            temporary: None,
        }),
        None => Decision::Fatal(vec![Notice::UnknownImageEngine]),
    }
}

fn animation(path: &str, settings: &Preparation, application_directory: &Path) -> Decision {
    match auto_skip(path, false, settings) {
        AutoSkip::Skip => return Decision::Skip,
        AutoSkip::Fatal(notices) => return Decision::Fatal(notices),
        AutoSkip::Continue => {}
    }
    let extension = Path::new(path)
        .extension()
        .and_then(|extension| extension.to_str())
        .unwrap_or_default();
    if extension.eq_ignore_ascii_case("apng") {
        return animation_job("apng-animation", settings, application_directory);
    }
    Decision::Work(Work {
        worker: "realcugan-ncnn-vulkan-gif",
        exclusive: true,
        engine: None,
        temporary: None,
    })
}

fn animation_job(
    worker: &'static str,
    settings: &Preparation,
    application_directory: &Path,
) -> Decision {
    let (available, runtime_unavailable) = animation_available(settings, application_directory);
    if !available {
        return Decision::Fail(vec![Notice::ApngUnavailable {
            engine: settings.animation_engine.clone(),
            model: settings.animation_model.clone(),
            runtime_unavailable,
        }]);
    }
    Decision::Work(Work {
        worker,
        exclusive: true,
        engine: None,
        temporary: None,
    })
}

fn video(path: &str, settings: &Preparation) -> Decision {
    match auto_skip(path, true, settings) {
        AutoSkip::Skip => return Decision::Skip,
        AutoSkip::Fatal(notices) => return Decision::Fatal(notices),
        AutoSkip::Continue => {}
    }
    let engine = if settings.video_only {
        99
    } else {
        settings.video_engine
    };
    if video_worker(engine, settings.video_segment).is_none() {
        return Decision::Fail(vec![Notice::VideoEngineUnavailable]);
    }
    // The original queue prepared a temporary record only for a double ratio
    // that no already validated engine could reach.
    let mut temporary = None;
    if settings.video_ratio != settings.video_ratio.trunc()
        && engine != 99
        && !matches!(engine, 0..=4 | 6)
        && !matches!(engine, 5 | 7 | 8)
    {
        match double_ratio(path, settings.video_ratio) {
            Ok(record) => temporary = record,
            Err(notices) => return Decision::Fail(notices),
        }
    }
    Decision::Work(Work {
        worker: video_worker(engine, settings.video_segment).unwrap_or_default(),
        exclusive: true,
        engine: Some(engine),
        temporary,
    })
}

fn image_worker(index: i32) -> Option<&'static str> {
    usize::try_from(index)
        .ok()
        .and_then(|index| IMAGE_WORKERS.get(index).copied())
}

fn video_worker(engine: i32, segment: bool) -> Option<&'static str> {
    match engine {
        99 => Some("video-interpolation"),
        0..=4 | 6 => Some(if segment {
            "video-waifu-srmd-segmented"
        } else {
            "video-waifu-srmd-whole"
        }),
        5 | 7 | 8 => Some("video-real-ncnn"),
        _ => None,
    }
}

fn auto_skip(path: &str, video: bool, settings: &Preparation) -> AutoSkip {
    if !settings.auto_skip || (video && settings.video_only) {
        return AutoSkip::Continue;
    }
    let record = match resolution_lookup(path) {
        Ok((record, _)) => record,
        Err(detail) => return AutoSkip::Fatal(vec![Notice::CustomResolutionInspect { detail }]),
    };
    let Some(record) = record else {
        return AutoSkip::Continue;
    };
    let target_width = parse_i32(
        record
            .get("width")
            .and_then(Value::as_str)
            .unwrap_or_default(),
    );
    let target_height = parse_i32(
        record
            .get("height")
            .and_then(Value::as_str)
            .unwrap_or_default(),
    );
    let (source_width, source_height) = if video {
        match video_dimensions(path) {
            Ok(dimensions) => dimensions,
            Err(detail) => {
                return AutoSkip::Fatal(vec![
                    Notice::VideoProbeFailed { detail },
                    Notice::SourceDimensionsUnreadable {
                        path: path.to_owned(),
                    },
                ])
            }
        }
    } else {
        // The image inspector reports unusable dimensions as a failed inspect.
        match image_dimensions(path) {
            Ok(dimensions) => dimensions,
            Err(_) => {
                return AutoSkip::Fatal(vec![Notice::ImageResolutionUnreadable {
                    path: path.to_owned(),
                }])
            }
        }
    };
    if source_width <= 0 || source_height <= 0 {
        return AutoSkip::Fatal(vec![Notice::SourceDimensionsUnreadable {
            path: path.to_owned(),
        }]);
    }
    let skip = progress::execute(ProgressRequest::AutoSkip {
        source_width,
        source_height,
        target_width,
        target_height,
    })
    .ok()
    .and_then(|data| data.get("skip").and_then(Value::as_bool))
    .unwrap_or(false);
    if skip {
        AutoSkip::Skip
    } else {
        AutoSkip::Continue
    }
}

fn double_ratio(path: &str, ratio: f64) -> Result<Option<Temporary>, Vec<Notice>> {
    let (record, session) = match resolution_lookup(path) {
        Ok(lookup) => lookup,
        Err(detail) => return Err(vec![Notice::CustomResolutionInspect { detail }]),
    };
    if record.is_some() {
        return Ok(None);
    }
    let (source_width, source_height) = match video_dimensions(path) {
        Ok(dimensions) => dimensions,
        Err(detail) => {
            return Err(vec![
                Notice::VideoProbeFailed { detail },
                Notice::VideoResolutionUnreadable {
                    path: path.to_owned(),
                    ratio: ratio as i32,
                },
            ])
        }
    };
    let mut height = (ratio * f64::from(source_height)).round() as i32;
    let mut width = (ratio * f64::from(source_width)).round() as i32;
    if height < 1 || width < 1 {
        return Err(vec![Notice::VideoResolutionUnreadable {
            path: path.to_owned(),
            ratio: ratio as i32,
        }]);
    }
    if height % 2 != 0 {
        height += 1;
    }
    if width % 2 != 0 {
        width += 1;
    }
    match set_temporary(path, width, height, &session) {
        Ok(temporary) => Ok(Some(temporary)),
        Err(detail) => Err(vec![Notice::TemporaryResolutionSetFailed { detail }]),
    }
}

fn resolution_lookup(path: &str) -> Result<(Option<Value>, String), String> {
    let value = resolution::execute(
        resolution::Request::Lookup {
            fullpath: path.to_owned(),
            owner: None,
        },
        None,
        None,
    )?;
    let session = value
        .get("session")
        .and_then(Value::as_str)
        .unwrap_or_default()
        .to_owned();
    let record = match value.get("record") {
        Some(Value::Object(_)) => value.get("record").cloned(),
        _ => None,
    };
    Ok((record, session))
}

fn temporary_owner(path: &str) -> String {
    format!(
        "queue-{}-{}-{path}",
        std::process::id(),
        NEXT_PROBE.fetch_add(1, Ordering::Relaxed)
    )
}

fn set_temporary(path: &str, width: i32, height: i32, session: &str) -> Result<Temporary, String> {
    let owner = temporary_owner(path);
    let operation = format!("{owner}:set");
    let value = resolution::execute(
        resolution::Request::TemporarySet {
            owner: owner.clone(),
            record: Record {
                fullpath: path.to_owned(),
                height: height.to_string(),
                width: width.to_string(),
            },
        },
        Some(session),
        Some(&operation),
    )?;
    if value.get("applied").and_then(Value::as_bool) != Some(true) {
        return Err(value
            .get("message")
            .and_then(Value::as_str)
            .unwrap_or("resolution operation was rejected")
            .to_owned());
    }
    Ok(Temporary {
        owner,
        fullpath: path.to_owned(),
    })
}

/// Remove the temporary record a queued row created.
pub(crate) fn remove_temporary(temporary: &Temporary) -> Result<(), String> {
    let (_, session) = resolution_lookup(&temporary.fullpath)?;
    let operation = format!("{}:remove", temporary.owner);
    let value = resolution::execute(
        resolution::Request::TemporaryRemove {
            owner: temporary.owner.clone(),
            fullpath: temporary.fullpath.clone(),
        },
        Some(&session),
        Some(&operation),
    )?;
    if value.get("applied").and_then(Value::as_bool) != Some(true) {
        return Err(value
            .get("message")
            .and_then(Value::as_str)
            .unwrap_or("resolution operation was rejected")
            .to_owned());
    }
    Ok(())
}

fn image_dimensions(path: &str) -> Result<(i32, i32), String> {
    let data = crate::image::image_media::run(
        &probe_id("image"),
        ImageMediaRequest::Inspect {
            input_path: path.to_owned(),
        },
    )?;
    let width = i32_field(data.get("width"));
    let height = i32_field(data.get("height"));
    if width <= 0 || height <= 0 {
        return Err("invalid image dimensions".into());
    }
    Ok((width, height))
}

fn video_dimensions(path: &str) -> Result<(i32, i32), String> {
    let data = crate::media::video::media::run_request(
        &probe_id("video"),
        &VideoMediaRequest::Probe {
            input_path: path.to_owned(),
            timeout_ms: 60000,
        },
    )?;
    Ok((i32_field(data.get("width")), i32_field(data.get("height"))))
}

fn animation_available(settings: &Preparation, application_directory: &Path) -> (bool, bool) {
    let engine = settings.animation_engine.as_str();
    let runtime_available = crate::runtime::runtime_records(application_directory)
        .iter()
        .any(|record| record.engine == engine && record.available);
    if engine.is_empty() {
        return (false, !runtime_available);
    }
    // The core serving process_apng always offers that capability.
    let model_free = MODEL_FREE_ENGINES.contains(&engine);
    let models = crate::runtime::manifest::model_records(application_directory);
    let model_available = models
        .iter()
        .any(|record| record.name == settings.animation_model.as_str() && record.available);
    (
        runtime_available && (model_free || (!models.is_empty() && model_available)),
        !runtime_available,
    )
}

#[cfg(test)]
mod tests {
    use super::{image_worker, video_worker, Notice};

    #[test]
    fn every_image_engine_names_its_worker() {
        assert_eq!(image_worker(0), Some("waifu2x-ncnn-vulkan-image"));
        assert_eq!(image_worker(3), Some("anime4k-image"));
        assert_eq!(image_worker(8), Some("realcugan-ncnn-vulkan-image"));
        assert_eq!(image_worker(-1), None);
        assert_eq!(image_worker(9), None);
    }

    #[test]
    fn every_video_engine_names_its_worker() {
        assert_eq!(video_worker(99, false), Some("video-interpolation"));
        assert_eq!(video_worker(0, false), Some("video-waifu-srmd-whole"));
        assert_eq!(video_worker(6, true), Some("video-waifu-srmd-segmented"));
        assert_eq!(video_worker(8, false), Some("video-real-ncnn"));
        assert_eq!(video_worker(-1, false), None);
        assert_eq!(video_worker(9, false), None);
    }

    #[test]
    fn notices_keep_their_code_and_payload() {
        let notice = Notice::ApngUnavailable {
            engine: "realcugan-ncnn-vulkan".into(),
            model: "models-se".into(),
            runtime_unavailable: true,
        };
        let value = serde_json::to_value(notice).expect("notice");
        assert_eq!(value["code"], serde_json::json!("apng_unavailable"));
        assert_eq!(value["engine"], serde_json::json!("realcugan-ncnn-vulkan"));
        assert_eq!(value["runtime_unavailable"], serde_json::json!(true));
    }
}
