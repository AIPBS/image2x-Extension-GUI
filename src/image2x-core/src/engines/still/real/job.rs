//! Real-CUGAN and RealSR still-image jobs with one cancellation lifetime.
use crate::engines::still::image::{run_real_in_scope, Request};
use crate::ipc::cancel::frames::Cancellation;
use crate::ipc::protocol::ImageJobStage;
use serde::Deserialize;
use serde_json::{json, Value};
use std::collections::HashSet;
use std::path::Path;

#[derive(Debug, Deserialize)]
pub struct Job {
    pub(crate) original: String,
    #[serde(default)]
    directory: String,
    engine: String,
    preprocess: bool,
    alpha: bool,
    scale: f64,
    custom: Option<[i32; 2]>,
    denoise: i32,
    variant: i32,
    always_use_2x: bool,
    tta: bool,
    multi_gpu: bool,
    gpu: String,
    #[serde(default)]
    gpu_ids: Option<String>,
    #[serde(default, deserialize_with = "crate::engines::selection::deserialize_snapshot")]
    devices: Option<Vec<crate::engines::selection::Gpu>>,
    tile: String,
    timeout_ms: u64,
    configured_retry_count: i32,
    force_retry_count: i32,
    #[serde(deserialize_with = "crate::image::resolution::aspect")]
    aspect: String,
    format: String,
    quality: u32,
    auto_alpha: bool,
    check_alpha: bool,
    #[serde(default)]
    source_has_alpha: Option<bool>,
}

fn field<'a>(value: &'a Value, key: &str) -> Result<&'a str, String> {
    value
        .get(key)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("missing image {key}"))
}

fn gpu_ids(raw: &str) -> Option<Vec<String>> {
    let mut seen = HashSet::new();
    raw.split(',')
        .map(|value| {
            let id = value.trim().parse::<u32>().ok()?;
            seen.insert(id).then(|| id.to_string())
        })
        .collect()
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

fn run_staged(id: &str, job: Job, application: &Path, cancel: &Cancellation) -> Result<Value, String> {
    let is_cugan = match job.engine.as_str() {
        "realcugan-ncnn-vulkan" => true,
        "realsr-ncnn-vulkan" => false,
        _ => return Err("unsupported Real image engine".into()),
    };
    let devices = if is_cugan && job.multi_gpu && job.devices.is_none() {
        match &job.gpu_ids {
            Some(raw) => match gpu_ids(raw) {
                Some(devices) => Some(devices),
                None => return Ok(json!({"succeeded": false, "cleanup_confirmed": true,
                    "code": "distinct_gpu_ids",
                    "diagnostic": "Enter distinct numeric Real-CUGAN GPU IDs."})),
            },
            None => None,
        }
    } else {
        None
    };
    let runtime = crate::runtime::runtime_records(application)
        .into_iter()
        .find(|record| record.engine == job.engine && record.available)
        .ok_or("image runtime is unavailable")?;
    let executable = runtime
        .executable
        .to_str()
        .ok_or("invalid image executable path")?;
    let scale_label = crate::image::still_options::scale_label(job.scale, job.custom);
    let retry_count = crate::image::still_options::retry_count(
        &job.engine,
        job.configured_retry_count,
        job.force_retry_count,
    )?;
    let lease = if job.multi_gpu {
        Some(match &job.devices {
            Some(snapshot) => {
                // The image editor supplies its ID list in one snapshot row.
                let selected = if is_cugan && snapshot.len() == 1 && snapshot[0].enabled
                    && (snapshot[0].id.contains(',')
                        || job.gpu_ids.as_deref() == Some(snapshot[0].id.as_str())) {
                    let ids = match gpu_ids(&snapshot[0].id) {
                        Some(ids) => ids,
                        None => return Ok(json!({"succeeded": false, "cleanup_confirmed": true,
                            "code": "distinct_gpu_ids",
                            "diagnostic": "Enter distinct numeric Real-CUGAN GPU IDs."})),
                    };
                    ids.into_iter().map(|id| crate::engines::selection::Gpu {
                        id, tile: snapshot[0].tile.clone(), enabled: true,
                    }).collect()
                } else {
                    snapshot.clone()
                };
                crate::engines::still::srmd::gpu::Lease::selected(id, &job.engine, selected)
            }
            None => crate::engines::still::srmd::gpu::Lease::register_with_devices(
                id, devices.map(|ids| (ids, job.tile.clone())),
            )?,
        })
    } else {
        None
    };
    let retry = crate::engines::still::retry::Lease::register_for(
        id,
        if is_cugan {
            "realcugan-ncnn-vulkan"
        } else {
            "realsr-ncnn-vulkan"
        },
    )?;
    let mut retry_generation = retry.current();
    for attempt in 0..2 {
        if cancel.is_cancelled() {
            return Err("image job cancelled".into());
        }
        let directory = if attempt == 0 {
            job.directory.clone()
        } else {
            let path = Path::new(&job.directory).join("alpha-retry");
            std::fs::create_dir(&path).map_err(|e| format!("alpha retry staging: {e}"))?;
            path.to_str()
                .ok_or("invalid alpha retry staging path")?
                .to_owned()
        };
        let prepared = run_real_in_scope(
            Request::Prepare {
                original: job.original.clone(),
                directory: directory.clone(),
                preprocess: job.preprocess,
                alpha: job.alpha || attempt == 1,
                scale: job.scale,
                custom: job.custom,
                denoise: job.denoise,
            },
            cancel,
            !is_cugan,
        )?;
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
        let names = &prepared["names"];
        let base = field(names, "base_name")?.to_owned();
        let extension = field(names, "extension")?.to_owned();
        let (engine_scale, model, plan) = if is_cugan {
            let plan = crate::engines::still::real::realcugan::plan(
                &crate::engines::still::real::realcugan::RealcuganPlanRequest {
                    input_path: source.clone(),
                    directory: directory.clone(),
                    base_name: base,
                    extension,
                    scale,
                    denoise: job.denoise,
                    always_use_2x: job.always_use_2x,
                    settings: Some(crate::engines::still::real::realcugan::RealcuganSettings {
                        variant: job.variant,
                        multi_gpu: job.multi_gpu,
                        tta: Some(job.tta),
                        devices: vec![crate::engines::still::real::realcugan::RealcuganDevice {
                            gpu: job.gpu.clone(),
                            tile: job.tile.clone(),
                        }],
                    }),
                },
            )?;
            (
                plan.scale,
                plan.model.ok_or("missing Real-CUGAN model")?,
                plan.stages,
            )
        } else {
            let plan = crate::engines::still::real::realsr::plan(
                &crate::engines::still::real::realsr::RealsrPlanRequest {
                    input_path: source.clone(),
                    directory: directory.clone(),
                    base_name: base,
                    extension,
                    scale,
                    settings: Some(crate::engines::still::real::realsr::RealsrSettings {
                        variant: job.variant,
                        engine_directory: runtime
                            .directory
                            .to_str()
                            .ok_or("invalid runtime path")?
                            .to_owned(),
                        tta: job.tta,
                        multi_gpu: job.multi_gpu,
                        devices: vec![crate::engines::still::real::realsr::RealsrDevice {
                            gpu: job.gpu.clone(),
                            tile: job.tile.clone(),
                        }],
                    }),
                },
            )?;
            (
                plan.scale,
                plan.model.ok_or("missing RealSR model")?,
                plan.stages,
            )
        };
        if !crate::runtime::manifest::model_records(application)
            .into_iter()
            .any(|record| record.name == model && record.engine == job.engine && record.available)
        {
            return Err(format!("model is unavailable: {model}"));
        }
        let stages: Vec<ImageJobStage> = plan
            .into_iter()
            .map(|stage| ImageJobStage {
                input_path: stage.input_path,
                output_path: stage.output_path,
                args: stage.args,
            })
            .collect();
        // Keep assignments for the lifetime of this scale plan, including forced retries.
        let mut devices: Vec<Option<(String, String)>> = vec![None; stages.len()];
        let mut attempts_left = u64::from(retry_count) + 1;
        let result = loop {
            let child = cancel.interruptible(retry.generation.clone(), retry_generation);
            let mut attempted = 0u64;
            let result = {
                let mut allocate = |index: usize,
                                    stage: &ImageJobStage|
                 -> Result<Vec<String>, String> {
                    let Some(lease) = lease.as_ref() else {
                        if index == 0 {
                            attempted += 1;
                        }
                        return Ok(stage.args.clone());
                    };
                    if devices[index].is_none() {
                        devices[index] = Some(lease.request(index, &child, job.timeout_ms)?);
                    }
                    let (gpu, tile) = devices[index].as_ref().ok_or("missing GPU allocation")?;
                    let mut args = Vec::new();
                    let mut offset = 0;
                    while offset < stage.args.len() {
                        if stage.args[offset] == "-g" || stage.args[offset] == "-t" {
                            offset += 2;
                        } else {
                            args.push(stage.args[offset].clone());
                            offset += 1;
                        }
                    }
                    args.extend(["-g".into(), gpu.clone(), "-t".into(), tile.clone()]);
                    if index == 0 {
                        attempted += 1;
                    }
                    Ok(args)
                };
                crate::runtime::process::run_image_job_in_scope_with_allocator(
                    executable,
                    &runtime.directory,
                    &stages,
                    job.timeout_ms,
                    attempts_left.saturating_sub(1).min(u64::from(u32::MAX)) as u32,
                    &child,
                    Some(&mut allocate),
                )
            };
            let next = retry.current();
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
                json!({"succeeded": false, "cleanup_confirmed": cleanup_confirmed, "diagnostic": result.diagnostic}),
            );
        }
        let input = stages
            .last()
            .ok_or("image plan has no stages")?
            .output_path
            .clone();
        let output = field(
            names,
            if custom.is_some() {
                "custom_output"
            } else {
                "output"
            },
        )?
        .to_owned();
        let finished = run_real_in_scope(
            Request::Finish {
                original: job.original.clone(),
                input,
                source,
                directory,
                scale,
                engine_scale,
                custom,
                aspect: job.aspect.clone(),
                output,
                format: job.format.clone(),
                quality: job.quality,
                auto_alpha: job.auto_alpha,
                check_alpha: job.check_alpha && attempt == 0,
                scale_label: scale_label.clone(),
                denoise: job.denoise,
                source_has_alpha: job.source_has_alpha,
            },
            cancel,
            !is_cugan,
        )?;
        if finished["retry_alpha"]
            .as_bool()
            .ok_or("invalid alpha retry decision")?
        {
            continue;
        }
        return Ok(json!({"succeeded": true, "cleanup_confirmed": true,
            "output_path": field(&finished, "output_path")?, "alpha_reprocessed": attempt == 1}));
    }
    Err("alpha retry did not complete".into())
}
