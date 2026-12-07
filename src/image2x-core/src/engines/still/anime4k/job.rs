//! Complete Anime4K still-image processing under one cancellation lifetime.
use crate::engines::still::anime4k::image::{ImageRequest, Settings};
use crate::engines::still::image::{run_in_scope, Request};
use crate::image::image_media_request::ImageMediaRequest;
use crate::ipc::cancel::frames::Cancellation;
use serde::Deserialize;
use serde_json::{json, Value};
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

#[derive(Debug, Deserialize)]
#[serde(untagged)]
enum EngineSettings {
    Anime(Settings),
    Converter(crate::engines::still::converter::Settings),
}

#[derive(Debug, Deserialize)]
pub struct Job {
    pub(crate) original: String,
    #[serde(default)]
    directory: String,
    preprocess: bool,
    alpha: bool,
    scale: f64,
    custom: Option<[i32; 2]>,
    denoise: i32,
    settings: EngineSettings,
    allocate_gpu: bool,
    #[serde(default, deserialize_with = "crate::engines::selection::deserialize_snapshot")]
    devices: Option<Vec<crate::engines::selection::Gpu>>,
    timeout_ms: u64,
    configured_retry_count: i32,
    force_retry_count: i32,
    #[serde(deserialize_with = "crate::image::resolution::aspect")]
    aspect: String,
    format: String,
    quality: u32,
    auto_alpha: bool,
    check_alpha: bool,
    pre_filter_enabled: Option<bool>,
    pre_filter_flags: Option<[bool; 7]>,
    post_filter_enabled: Option<bool>,
    post_filter_flags: Option<[bool; 7]>,
}

fn filters(enabled: Option<bool>, flags: Option<[bool; 7]>) -> Result<Option<Option<u8>>, String> {
    match (enabled, flags) {
        (None, None) => Ok(None),
        (Some(false), Some(_)) => Ok(Some(None)),
        (Some(true), Some(flags)) => {
            let mask = flags
                .into_iter()
                .enumerate()
                .fold(0u8, |mask, (index, enabled)| {
                    mask | (u8::from(enabled) << index)
                });
            Ok(Some(Some(mask)))
        }
        _ => Err("incomplete Anime4K filter settings".into()),
    }
}

fn field<'a>(value: &'a Value, key: &str) -> Result<&'a str, String> {
    value
        .get(key)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("missing image {key}"))
}

pub(crate) fn run(id: &str, mut job: Job, application: &Path, cancel: &Cancellation) -> Result<Value, String> {
    if !job.directory.is_empty() {
        return run_staged(id, job, application, cancel);
    }
    let workspace = crate::engines::still::srmd::workspace::Workspace::create_at_source(&job.original)?;
    job.directory = workspace.path().to_str().ok_or("invalid image staging path")?.to_owned();
    let mut result = run_staged(id, job, application, cancel);
    if result.as_ref().ok().and_then(|value| value["cleanup_confirmed"].as_bool()) == Some(true) {
        if let Err(error) = workspace.cleanup() {
            if let Ok(value) = &mut result {
                let diagnostic = value["diagnostic"].as_str().unwrap_or("");
                let message = if !cancel.is_cancelled()
                    && value["succeeded"].as_bool() == Some(false) && !diagnostic.is_empty() {
                    format!("{diagnostic}; {error}")
                } else {
                    error
                };
                value["diagnostic"] = message.into();
            }
        }
    } else if let Ok(value) = &mut result {
        value["diagnostic"] = format!(
            "{}; image staging retained at {}",
            value["diagnostic"].as_str().unwrap_or(""),
            workspace.path().display()
        ).into();
    }
    result.map_err(|error| format!("{error}; image staging retained at {}", workspace.path().display()))
}

fn run_staged(id: &str, mut job: Job, application: &Path, cancel: &Cancellation) -> Result<Value, String> {
    macro_rules! preparation {
        ($operation:expr) => {
            match $operation {
                Ok(value) => value,
                Err(error) => {
                    if cancel.is_cancelled() {
                        let confirmed = !error.contains("cleanup")
                            && !error.contains("retained");
                        return Ok(json!({"succeeded": false, "cleanup_confirmed": confirmed,
                            "attempts": 0, "diagnostic": error}));
                    }
                    return Err(error);
                }
            }
        };
    }
    let engine = match &job.settings {
        EngineSettings::Anime(_) => "anime4k",
        EngineSettings::Converter(_) => "waifu2x-converter",
    };
    if job.allocate_gpu {
        if let (Some(devices), EngineSettings::Converter(settings)) = (&job.devices, &mut job.settings) {
            let selected = crate::engines::selection::select(crate::engines::selection::Request {
                engine: engine.into(), gpus: devices.clone(),
            })?;
            settings.processor = Some(selected.gpu.parse().map_err(|_| "invalid Converter processor")?);
            settings.block_size = selected.tile;
        }
    }
    let runtime = crate::runtime::runtime_records(application)
        .into_iter()
        .find(|record| record.engine == engine && record.available)
        .ok_or_else(|| format!("{engine} runtime is unavailable"))?;
    if engine == "waifu2x-converter" {
        crate::engines::still::converter::validate_models(&runtime.directory, job.denoise)?;
    }
    let program = runtime
        .executable
        .to_str()
        .ok_or("invalid engine executable path")?;
    if let EngineSettings::Anime(settings) = &mut job.settings {
        if let Some(filters) = filters(job.pre_filter_enabled, job.pre_filter_flags)? {
            settings.pre_processing_filters = filters;
        }
        if let Some(filters) = filters(job.post_filter_enabled, job.post_filter_flags)? {
            settings.post_processing_filters = filters;
        }
    }
    let scale_label = crate::image::still_options::scale_label(job.scale, job.custom);
    let retry_count = crate::image::still_options::retry_count(
        engine,
        job.configured_retry_count,
        job.force_retry_count,
    )?;
    // The job accepts forced retries for as long as it runs; the core counts them.
    let retry_signal = crate::engines::still::retry::Lease::register_for(id, engine)?;
    let mut forced_retries = Some(crate::engines::still::anime4k::image::ForcedRetry::new(
        &retry_signal.generation,
    ));
    static NEXT_WORK: AtomicU64 = AtomicU64::new(0);
    let work = loop {
        let path = Path::new(&job.directory).join(format!(
            "attempt-{}-{}",
            std::process::id(),
            NEXT_WORK.fetch_add(1, Ordering::Relaxed)
        ));
        match std::fs::create_dir(&path) {
            Ok(()) => break path,
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("Anime4K staging: {error}")),
        }
    };
    let inspection = preparation!(crate::image::image_media::run_in_scope(
        ImageMediaRequest::Inspect {
            input_path: job.original.clone()
        },
        cancel,
    ));
    if let EngineSettings::Anime(settings) = &mut job.settings {
        settings.preserve_alpha = inspection["alpha"]
            .as_bool()
            .ok_or("invalid alpha inspection")?;
    }
    for attempt in 0..2 {
        if cancel.is_cancelled() {
            return Ok(json!({"succeeded": false, "cleanup_confirmed": true,
                "attempts": 0, "diagnostic": "image job cancelled"}));
        }
        let directory = if attempt == 0 {
            work.to_str().ok_or("invalid staging path")?.to_owned()
        } else {
            let path = work.join("alpha-retry");
            std::fs::create_dir(&path).map_err(|e| format!("alpha retry staging: {e}"))?;
            path.to_str().ok_or("invalid staging path")?.to_owned()
        };
        let prepared = preparation!(run_in_scope(
            Request::Prepare {
                original: job.original.clone(),
                directory: directory.clone(),
                preprocess: job.preprocess,
                alpha: job.alpha || attempt == 1,
                scale: job.scale,
                custom: job.custom,
                denoise: job.denoise,
            },
            cancel
        ));
        let source = field(&prepared, "source")?.to_owned();
        let scale = prepared["scale"]
            .as_i64()
            .and_then(|v| i32::try_from(v).ok())
            .ok_or("invalid image scale")?;
        let custom = if prepared["custom"]
            .as_bool()
            .ok_or("invalid custom resolution")?
        {
            Some([
                prepared["width"]
                    .as_i64()
                    .and_then(|v| i32::try_from(v).ok())
                    .ok_or("invalid width")?,
                prepared["height"]
                    .as_i64()
                    .and_then(|v| i32::try_from(v).ok())
                    .ok_or("invalid height")?,
            ])
        } else {
            None
        };
        let scaled = Path::new(&directory)
            .join("scaled.png")
            .to_str()
            .ok_or("invalid staging path")?
            .to_owned();
        if job.allocate_gpu && (engine == "anime4k" || job.devices.is_none()) {
            let (gpu, tile) = if let Some(devices) = &job.devices {
                let selected = preparation!(crate::engines::selection::select(
                    crate::engines::selection::Request {
                        engine: engine.into(), gpus: devices.clone(),
                    }
                ));
                (selected.gpu, selected.tile)
            } else {
                let device = preparation!(crate::engines::still::gpu::allocate(id, 1, cancel))
                    .into_iter().next().ok_or("missing Anime4K GPU selection")?;
                (device.gpu.ok_or("missing Anime4K GPU platform")?, device.tile)
            };
            let platform_id = gpu
                .parse::<u32>()
                .map_err(|_| "invalid Anime4K GPU platform")?;
            match &mut job.settings {
                EngineSettings::Anime(settings) => {
                    settings.gpu = Some(crate::engines::still::anime4k::image::Gpu {
                        platform_id,
                        device_id: tile,
                    })
                }
                EngineSettings::Converter(_) => {
                    return Err("invalid Converter GPU allocation".into())
                }
            }
        }
        let scale_value = u32::try_from(scale).map_err(|_| "invalid image scale")?;
        let stage = match &job.settings {
            EngineSettings::Anime(settings) => {
                let request = ImageRequest {
                    input_path: source.clone(),
                    output_path: scaled.clone(),
                    scale: scale_value,
                    denoise: job.denoise,
                    settings: settings.clone(),
                    timeout_ms: job.timeout_ms,
                    retry_count,
                };
                crate::engines::still::anime4k::image::plan(&request)?
            }
            EngineSettings::Converter(settings) => crate::engines::still::converter::plan(
                &source,
                &scaled,
                scale_value,
                job.denoise,
                &runtime.directory,
                settings,
            )?,
        };
        let (result, attempts) = crate::engines::still::anime4k::image::run_attempts(
            program,
            &runtime.directory,
            stage,
            job.timeout_ms,
            retry_count,
            cancel,
            &mut forced_retries,
        );
        if !result.succeeded() {
            let confirmed = !result.diagnostic.contains("cleanup was not confirmed")
                && !result.diagnostic.contains("cleanup unconfirmed")
                && (!result.started || result.finished);
            let diagnostic = if result.stderr.trim().is_empty() {
                result.diagnostic
            } else {
                format!("{} {}", result.diagnostic, result.stderr.trim())
            };
            return Ok(json!({"succeeded": false, "cleanup_confirmed": confirmed,
                "attempts": attempts, "diagnostic": diagnostic}));
        }
        let names = crate::files::naming::image_names(
            &source,
            &job.original,
            scale,
            if custom.is_none() && job.denoise != -1 {
                Some(job.denoise)
            } else {
                None
            },
            custom.map(|[width, height]| (width, height)),
        )
        .map_err(|e| e.to_string())?;
        let output = field(
            &names,
            if custom.is_some() {
                "custom_output"
            } else {
                "output"
            },
        )?
        .to_owned();
        let input = if let Some([width, height]) = custom {
            let resized = Path::new(&directory)
                .join("resized.png")
                .to_str()
                .ok_or("invalid staging path")?
                .to_owned();
            crate::image::image_media::run_in_scope(
                ImageMediaRequest::Resize {
                    input_path: scaled,
                    output_path: resized.clone(),
                    width: u32::try_from(width).map_err(|_| "invalid width")?,
                    height: u32::try_from(height).map_err(|_| "invalid height")?,
                    aspect: job.aspect.clone(),
                },
                cancel,
            )?;
            resized
        } else {
            scaled
        };
        let finished = crate::image::image_media::run_in_scope(
            ImageMediaRequest::PrepareOutput {
                original_path: job.original.clone(),
                input_path: input,
                output_path: output,
                format: job.format.clone(),
                quality: job.quality,
                auto_alpha: job.auto_alpha,
                scale_label: scale_label.clone(),
                denoise: if job.denoise == -1 {
                    None
                } else {
                    Some(job.denoise)
                },
            },
            cancel,
        )?;
        let input = field(&finished, "input_path")?.to_owned();
        let output = field(&finished, "output_path")?.to_owned();
        if job.check_alpha && job.auto_alpha && attempt == 0 {
            let alpha = crate::image::image_media::run_in_scope(
                ImageMediaRequest::CheckAlphaLoss {
                    original_path: job.original.clone(),
                    output_path: input.clone(),
                },
                cancel,
            )?;
            if alpha["alpha_lost"]
                .as_bool()
                .ok_or("invalid alpha inspection result")?
            {
                continue;
            }
        }
        crate::image::image_media::run_in_scope(
            ImageMediaRequest::Publish {
                input_path: input,
                output_path: output.clone(),
                original_path: job.original.clone(),
            },
            cancel,
        )?;
        return Ok(json!({"succeeded": true, "cleanup_confirmed": true,
            "output_path": output, "alpha_reprocessed": attempt == 1}));
    }
    Err("alpha retry did not complete".into())
}
