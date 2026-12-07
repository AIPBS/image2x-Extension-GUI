//! Complete Waifu still-image job, including the alpha repair pass.
use crate::engines::still::image::{run_in_scope, Request};
use crate::engines::still::waifu2x::plan::{Waifu2xDevice, Waifu2xOptions, Waifu2xPlanRequest};
use crate::ipc::cancel::frames::Cancellation;
use serde::Deserialize;
use serde_json::{json, Value};
use std::path::Path;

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
    #[serde(default)]
    model: Option<String>,
    #[serde(default)]
    model_index: Option<i32>,
    #[serde(default)]
    style_index: Option<i32>,
    tta: bool,
    multi_gpu: bool,
    #[serde(default, deserialize_with = "crate::engines::selection::deserialize_snapshot")]
    devices: Option<Vec<crate::engines::selection::Gpu>>,
    gpu: Option<String>,
    tile: u32,
    timeout_ms: u64,
    configured_retry_count: i32,
    force_retry_count: i32,
    #[serde(deserialize_with = "crate::image::resolution::aspect")]
    aspect: String,
    format: String,
    quality: u32,
    auto_alpha: bool,
    #[serde(default)]
    check_alpha: Option<bool>,
    #[serde(default)]
    version_index: Option<i32>,
    #[serde(default)]
    reprocess: bool,
}

fn string<'a>(value: &'a Value, key: &str) -> Result<&'a str, String> {
    value
        .get(key)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("missing image {key}"))
}

pub(crate) fn run(
    id: &str,
    mut job: Job,
    application: &Path,
    cancel: &Cancellation,
) -> Result<Value, String> {
    if !job.directory.is_empty() {
        return run_staged(id, job, application, cancel);
    }
    let workspace = crate::engines::still::srmd::workspace::Workspace::create_at_source(&job.original)?;
    job.directory = workspace.path().to_str().ok_or("invalid image staging path")?.to_owned();
    let mut result = run_staged(id, job, application, cancel);
    // Child processes own staging until their termination has been confirmed.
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

fn run_staged(
    id: &str,
    job: Job,
    application: &Path,
    cancel: &Cancellation,
) -> Result<Value, String> {
    let model = match (job.model_index, job.style_index) {
        (Some(1), Some(_)) => "waifu2x-cunet",
        (Some(_), Some(0)) => "waifu2x-upconv-anime",
        (Some(_), Some(_)) => "waifu2x-upconv-photo",
        (None, None) => job.model.as_deref().ok_or("missing waifu2x model")?,
        _ => return Err("invalid waifu2x model selection".into()),
    };
    let check_alpha = match job.version_index {
        Some(version) => !job.reprocess && version == 0,
        None => job.check_alpha.ok_or("missing waifu2x alpha policy")?,
    };
    let scale_label = crate::image::still_options::scale_label(job.scale, job.custom);
    let retry_count = crate::image::still_options::retry_count(
        "waifu2x-ncnn-vulkan",
        job.configured_retry_count,
        job.force_retry_count,
    )?;
    let gpu = crate::image::still_options::gpu(job.gpu.clone());
    let runtime = crate::runtime::runtime_records(application)
        .into_iter()
        .find(|record| record.engine == "waifu2x-ncnn-vulkan" && record.available)
        .ok_or("waifu2x runtime is unavailable")?;
    if !crate::runtime::manifest::model_records(application)
        .into_iter()
        .any(|record| {
            record.name == model && record.engine == "waifu2x-ncnn-vulkan" && record.available
        })
    {
        return Err(format!("model is unavailable: {model}"));
    }
    let program = runtime
        .executable
        .to_str()
        .ok_or("waifu2x executable path is not UTF-8")?;
    let retry_signal = crate::engines::still::retry::Lease::register(id)?;
    let mut retry_generation = retry_signal.current();
    let mut directory = job.directory.clone();
    for pass in 0..2 {
        if cancel.is_cancelled() {
            return Err("image job cancelled".into());
        }
        if pass == 1 {
            let retry = Path::new(&job.directory).join("alpha-retry");
            std::fs::create_dir(&retry).map_err(|e| format!("alpha retry staging: {e}"))?;
            directory = retry
                .to_str()
                .ok_or("invalid alpha retry staging path")?
                .to_owned();
        }
        let prepared = run_in_scope(
            Request::Prepare {
                original: job.original.clone(),
                directory: directory.clone(),
                preprocess: job.preprocess,
                alpha: job.alpha || pass == 1,
                scale: job.scale,
                custom: job.custom,
                denoise: job.denoise,
            },
            cancel,
        )?;
        let source = string(&prepared, "source")?.to_owned();
        let scale = prepared["scale"]
            .as_i64()
            .and_then(|n| i32::try_from(n).ok())
            .ok_or("invalid planned scale")?;
        let custom = if prepared["custom"]
            .as_bool()
            .ok_or("invalid custom resolution")?
        {
            Some([
                prepared["width"]
                    .as_i64()
                    .and_then(|n| i32::try_from(n).ok())
                    .ok_or("invalid width")?,
                prepared["height"]
                    .as_i64()
                    .and_then(|n| i32::try_from(n).ok())
                    .ok_or("invalid height")?,
            ])
        } else {
            None
        };
        let names = &prepared["names"];
        let plan = crate::engines::still::waifu2x::plan::plan(&Waifu2xPlanRequest {
            input_path: source.clone(),
            directory: directory.clone(),
            base_name: string(names, "base_name")?.to_owned(),
            extension: string(names, "extension")?.to_owned(),
            scale: u32::try_from(scale).map_err(|_| "invalid image scale")?,
            denoise: job.denoise,
        })?;
        let devices = vec![
            Waifu2xDevice {
                gpu: if job.multi_gpu { None } else { gpu.clone() },
                tile: job.tile,
            };
            plan.stages.len()
        ];
        let stages = crate::engines::still::waifu2x::plan::executable_stages(
            &plan,
            &Waifu2xOptions {
                model: model.to_owned(),
                tta: job.tta,
                devices,
            },
            &runtime.directory,
        )?;
        // Each pass takes the next shared-cursor device when it starts; retries
        // of that pass reuse the same assignment rather than advancing again.
        let mut assigned = vec![None; stages.len()];
        let mut attempts_left = u64::from(retry_count) + 1;
        let result = loop {
            let child = cancel.interruptible(retry_signal.generation.clone(), retry_generation);
            let mut attempted = 0u64;
            let result = {
                let mut prepare = |index: usize,
                                   stage: &crate::ipc::protocol::ImageJobStage|
                 -> Result<Vec<String>, String> {
                    if !job.multi_gpu {
                        if index == 0 {
                            attempted += 1;
                        }
                        return Ok(stage.args.clone());
                    }
                    if assigned[index].is_none() {
                        assigned[index] = Some(if let Some(devices) = &job.devices {
                            if child.is_cancelled() {
                                return Err("image job cancelled".into());
                            }
                            let selected = crate::engines::selection::select(
                                crate::engines::selection::Request {
                                    engine: "waifu2x-ncnn-vulkan".into(),
                                    gpus: devices.clone(),
                                },
                            )?;
                            Waifu2xDevice { gpu: Some(selected.gpu), tile: selected.tile }
                        } else {
                            crate::engines::still::gpu::allocate(id, 1, &child)?
                                .into_iter().next().ok_or("missing GPU allocation")?
                        });
                    }
                    let device = assigned[index].as_ref().ok_or("missing GPU allocation")?;
                    let mut args = stage.args.clone();
                    let tile = args
                        .iter()
                        .position(|arg| arg == "-t")
                        .ok_or("missing waifu2x tile option")?;
                    if tile + 1 >= args.len() {
                        return Err("missing waifu2x tile value".into());
                    }
                    args[tile + 1] = device.tile.to_string();
                    if let Some(gpu) = &device.gpu {
                        if gpu.is_empty() || !gpu.bytes().all(|byte| byte.is_ascii_digit()) {
                            return Err("invalid waifu2x GPU ID".into());
                        }
                        args.splice(tile..tile, ["-g".to_owned(), gpu.clone()]);
                    }
                    if index == 0 {
                        attempted += 1;
                    }
                    Ok(args)
                };
                crate::runtime::process::run_image_job_in_scope_with_allocator(
                    program,
                    &runtime.directory,
                    &stages,
                    job.timeout_ms,
                    attempts_left.saturating_sub(1).min(u64::from(u32::MAX)) as u32,
                    &child,
                    Some(&mut prepare),
                )
            };
            let next = retry_signal.current();
            if result.succeeded()
                || cancel.is_cancelled()
                || next == retry_generation
                || result.diagnostic.contains("cleanup unconfirmed")
                || result.diagnostic.contains("cleanup was not confirmed")
                || (result.started && !result.finished)
            {
                retry_generation = next;
                break result;
            }
            attempts_left = attempts_left
                .saturating_sub(attempted)
                .saturating_add(next.saturating_sub(retry_generation))
                .max(1);
            retry_generation = next;
        };
        if !result.succeeded() {
            let cleanup_confirmed = !result.diagnostic.contains("cleanup was not confirmed")
                && (!result.started || result.finished);
            return Ok(
                json!({"succeeded": false, "cleanup_confirmed": cleanup_confirmed,
                "diagnostic": result.diagnostic}),
            );
        }
        let input = stages
            .last()
            .ok_or("image plan has no stages")?
            .output_path
            .clone();
        let output = string(
            names,
            if custom.is_some() {
                "custom_output"
            } else {
                "output"
            },
        )?
        .to_owned();
        let finished = run_in_scope(
            Request::Finish {
                original: job.original.clone(),
                input,
                source,
                directory: directory.clone(),
                scale,
                engine_scale: i32::try_from(plan.scale).map_err(|_| "invalid engine scale")?,
                custom,
                aspect: job.aspect.clone(),
                output,
                format: job.format.clone(),
                quality: job.quality,
                auto_alpha: job.auto_alpha,
                check_alpha: check_alpha && pass == 0,
                scale_label: scale_label.clone(),
                denoise: job.denoise,
                source_has_alpha: None,
            },
            cancel,
        )?;
        if finished["retry_alpha"]
            .as_bool()
            .ok_or("invalid alpha result")?
        {
            continue;
        }
        return Ok(json!({"succeeded": true, "cleanup_confirmed": true,
            "output_path": string(&finished, "output_path")?, "alpha_reprocessed": pass == 1}));
    }
    Err("alpha retry did not complete".into())
}
