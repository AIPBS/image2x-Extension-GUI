//! SRMD still-image attempts under one cancellation and staging lifetime.
use crate::engines::still::image::{run_in_scope, Request};
use crate::engines::still::srmd::plan::{SrmdDevice, SrmdPlanRequest};
use crate::ipc::cancel::frames::Cancellation;
use serde::Deserialize;
use serde_json::{json, Value};
use std::path::Path;

#[derive(Debug, Deserialize)]
pub struct Job {
    #[serde(default)]
    engine: Option<String>,
    #[serde(default)]
    caffe_model: Option<String>,
    #[serde(default)]
    caffe_process: Option<String>,
    #[serde(default)]
    caffe_gpu: Option<u32>,
    #[serde(default)]
    caffe_batch: Option<u32>,
    #[serde(default)]
    caffe_crop: Option<u32>,
    #[serde(default)]
    caffe_devices: Vec<crate::media::animation::engine::CaffeDevice>,
    pub(crate) original: String,
    directory: Option<String>,
    preprocess: bool,
    alpha: bool,
    scale: f64,
    custom: Option<[i32; 2]>,
    denoise: i32,
    tta: bool,
    multi_gpu: bool,
    #[serde(default, deserialize_with = "crate::engines::selection::deserialize_snapshot")]
    devices: Option<Vec<crate::engines::selection::Gpu>>,
    gpu: Option<String>,
    tile: i32,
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

#[derive(Debug, Deserialize)]
pub struct Completion {
    delete_original: bool,
    replace_original: bool,
    trash_original: bool,
    move_output: bool,
}

pub(crate) fn completion(request: Completion) -> Value {
    let original = if request.replace_original {
        "replace"
    } else if request.delete_original && request.trash_original {
        "trash"
    } else if request.delete_original {
        "remove"
    } else {
        "keep"
    };
    json!({"original": original, "move_output": request.move_output})
}

fn field<'a>(value: &'a Value, key: &str) -> Result<&'a str, String> {
    value
        .get(key)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("missing image {key}"))
}

pub(crate) fn run(id: &str, job: Job, application: &Path, cancel: &Cancellation) -> Result<Value, String> {
    if let Some(directory) = &job.directory {
        return run_in_workspace(id, &job, application, directory, cancel);
    }
    let workspace = crate::engines::still::srmd::workspace::Workspace::create(&job.original)?;
    let directory = workspace
        .path()
        .to_str()
        .ok_or("invalid image staging path")?;
    let result = run_in_workspace(id, &job, application, directory, cancel);
    match result {
        Ok(mut value) => {
            if value["cleanup_confirmed"].as_bool() == Some(true) {
                if let Err(error) = workspace.cleanup() {
                    value["diagnostic"] = error.into();
                }
            } else {
                value["diagnostic"] = format!(
                    "{}; image staging retained at {}",
                    value["diagnostic"].as_str().unwrap_or(""),
                    workspace.path().display()
                )
                .into();
            }
            Ok(value)
        }
        Err(error) => Err(format!(
            "{error}; image staging retained at {}",
            workspace.path().display()
        )),
    }
}

fn run_in_workspace(
    id: &str,
    job: &Job,
    application: &Path,
    workspace: &str,
    cancel: &Cancellation,
) -> Result<Value, String> {
    let engine = job.engine.as_deref().unwrap_or("srmd-ncnn-vulkan");
    if !matches!(engine, "srmd-ncnn-vulkan" | "srmd-cuda" | "waifu2x-caffe") {
        return Err("unsupported image engine".into());
    }
    if engine == "srmd-cuda" && !(-1..=10).contains(&job.denoise) {
        return Err("invalid SRMD CUDA denoise level".into());
    }
    let gpu = crate::image::still_options::gpu(job.gpu.clone());
    if engine == "srmd-cuda" && (job.tta || gpu.is_some() || job.tile != 0) {
        return Err("SRMD CUDA does not support TTA, GPU or tile selection".into());
    }
    if engine != "srmd-ncnn-vulkan" && job.multi_gpu {
        return Err("multi-GPU allocation is unavailable for this engine".into());
    }
    let scale_label = crate::image::still_options::scale_label(job.scale, job.custom);
    let retry_count = crate::image::still_options::retry_count(
        engine,
        job.configured_retry_count,
        job.force_retry_count,
    )?;
    let runtime = crate::runtime::runtime_records(application)
        .into_iter()
        .find(|record| record.engine == engine && record.available)
        .ok_or_else(|| {
            format!("{engine} executable or models are unavailable in the runtime directory")
        })?;
    if engine == "srmd-ncnn-vulkan"
        && !crate::runtime::manifest::model_records(application)
            .into_iter()
            .any(|record| {
                record.name == "srmd" && record.engine == "srmd-ncnn-vulkan" && record.available
            })
    {
        return Err("SRMD model is unavailable".into());
    }
    let executable = if engine == "srmd-cuda" {
        std::fs::canonicalize(&runtime.executable)
            .map_err(|error| format!("image engine executable: {error}"))?
    } else {
        runtime.executable.clone()
    };
    let executable = executable
        .to_str()
        .ok_or("invalid image engine executable path")?;
    let model = if engine == "waifu2x-caffe" {
        let selected = job.caffe_model.as_deref().ok_or("missing Caffe model")?;
        if !matches!(
            selected,
            "anime_style_art"
                | "anime_style_art_rgb"
                | "cunet"
                | "photo"
                | "upconv_7_anime_style_art_rgb"
                | "upconv_7_photo"
                | "upresnet10"
        ) {
            return Err("invalid Caffe model".into());
        }
        let path = runtime.directory.join("models").join(selected);
        if !path.is_dir() {
            return Err(format!("Caffe model is unavailable: {}", path.display()));
        }
        path
    } else {
        runtime.directory.join(if engine == "srmd-cuda" {
            "model"
        } else {
            "models-srmd"
        })
    };
    let model = if engine == "srmd-cuda" {
        std::fs::canonicalize(model).map_err(|error| format!("image model: {error}"))?
    } else {
        model
    };
    let model = model.to_str().ok_or("invalid image model path")?;
    let lease = if job.multi_gpu {
        Some(match &job.devices {
            Some(devices) => crate::engines::still::srmd::gpu::Lease::selected(id, engine, devices.clone()),
            None => crate::engines::still::srmd::gpu::Lease::register(id)?,
        })
    } else {
        None
    };
    let retry_signal = crate::engines::still::srmd::retry::Lease::register(id)?;
    let mut retry_generation = retry_signal.current();
    for attempt in 0..2 {
        if cancel.is_cancelled() {
            return Err("image job cancelled".into());
        }
        let directory = if attempt == 0 {
            workspace.to_owned()
        } else {
            let path = Path::new(workspace).join("alpha-retry");
            std::fs::create_dir(&path).map_err(|e| format!("alpha retry staging: {e}"))?;
            path.to_str()
                .ok_or("invalid alpha retry directory")?
                .to_owned()
        };
        let prepared = run_in_scope(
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
        )?;
        let source = field(&prepared, "source")?.to_owned();
        let scale = prepared["scale"]
            .as_i64()
            .and_then(|n| i32::try_from(n).ok())
            .ok_or("invalid image scale")?;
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
        let working = if engine == "srmd-cuda" {
            std::fs::canonicalize(&directory).map_err(|error| format!("SRMD staging: {error}"))?
        } else {
            runtime.directory.clone()
        };
        let input = if engine == "srmd-cuda" {
            let path = working.join("input.png");
            let mut source_file =
                std::fs::File::open(&source).map_err(|error| format!("SRMD input: {error}"))?;
            let mut staged = std::fs::OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&path)
                .map_err(|error| format!("reserve SRMD input: {error}"))?;
            std::io::copy(&mut source_file, &mut staged)
                .map_err(|error| format!("stage SRMD input: {error}"))?;
            path.to_str().ok_or("invalid SRMD staging path")?.to_owned()
        } else {
            source.clone()
        };
        let mut plan = crate::engines::still::srmd::plan::plan(&SrmdPlanRequest {
            input_path: input,
            directory: if engine == "srmd-cuda" {
                working
                    .to_str()
                    .ok_or("invalid SRMD staging path")?
                    .to_owned()
            } else {
                directory.clone()
            },
            base_name: if engine == "srmd-cuda" {
                "frame".into()
            } else {
                field(names, "base_name")?.to_owned()
            },
            extension: if engine == "srmd-cuda" {
                "png".into()
            } else {
                field(names, "extension")?.to_owned()
            },
            scale,
            denoise: job.denoise,
            model_path: model.to_owned(),
            tta: job.tta,
            devices: vec![SrmdDevice {
                gpu: gpu.clone(),
                tile: job.tile,
            }],
        })?;
        if engine == "srmd-cuda" {
            for (index, stage) in plan.stages.iter_mut().enumerate() {
                let denoise = if index == 0 { job.denoise } else { -1 };
                let filename = format!(
                    "{}_x{}.acc",
                    if denoise == -1 { "srnf" } else { "sr" },
                    plan.initial_scale
                );
                if !Path::new(model).join(&filename).is_file() {
                    return Err(format!("SRMD CUDA model is unavailable: {filename}"));
                }
                stage.args.truncate(8);
                stage.args.extend(["-m".into(), model.to_owned()]);
            }
        } else if engine == "waifu2x-caffe" {
            let process = job
                .caffe_process
                .as_deref()
                .ok_or("missing Caffe processor")?;
            if !(-1..=3).contains(&job.denoise) {
                return Err("invalid Caffe settings".into());
            }
            let settings = crate::media::animation::engine::CaffeSettings {
                process: process.to_owned(),
                gpu: job.caffe_gpu.unwrap_or(0),
                batch: job.caffe_batch.unwrap_or(0),
                crop: job.caffe_crop.unwrap_or(0),
                devices: job.caffe_devices.clone(),
            };
            let device = crate::media::animation::engine::caffe_device(&settings)?;
            for (index, stage) in plan.stages.iter_mut().enumerate() {
                let denoise = if index == 0
                    && job.caffe_model.as_deref() == Some("anime_style_art")
                    && job.denoise == 0
                {
                    1
                } else if index == 0 {
                    job.denoise
                } else {
                    -1
                };
                crate::engines::still::caffe::validate_models(Path::new(model), denoise)?;
                stage.args = vec![
                    "-i".into(),
                    stage.input_path.clone(),
                    "-o".into(),
                    stage.output_path.clone(),
                    "-m".into(),
                    if denoise < 0 {
                        "scale".into()
                    } else {
                        "noise_scale".into()
                    },
                    "-s".into(),
                    plan.initial_scale.to_string(),
                    "-n".into(),
                    denoise.max(0).to_string(),
                    "-p".into(),
                    process.into(),
                    "--model_dir".into(),
                    model.to_owned(),
                    "-t".into(),
                    if job.tta { "1".into() } else { "0".into() },
                    "-b".into(),
                    device.batch.to_string(),
                    "-c".into(),
                    device.crop.to_string(),
                ];
                if process != "cpu" {
                    stage.args.extend(["--gpu".into(), device.gpu.to_string()]);
                }
            }
        }
        let stages: Vec<crate::ipc::protocol::ImageJobStage> = plan
            .stages
            .into_iter()
            .map(|stage| crate::ipc::protocol::ImageJobStage {
                input_path: stage.input_path,
                output_path: stage.output_path,
                args: stage.args,
            })
            .collect();
        let mut assigned = vec![None; stages.len()];
        let mut attempts_left = u64::from(retry_count) + 1;
        let result = loop {
            let child = cancel.interruptible(retry_signal.generation.clone(), retry_generation);
            let mut attempted = 0u64;
            let result = {
                let mut prepare = |index: usize,
                                   stage: &crate::ipc::protocol::ImageJobStage|
                 -> Result<Vec<String>, String> {
                    let mut args = stage.args.clone();
                    if engine == "srmd-cuda" {
                        let relative = Path::new(&stage.input_path)
                            .strip_prefix(&working)
                            .map_err(|_| "SRMD staged input is outside its workspace")?;
                        let relative = relative.to_str().ok_or("invalid SRMD input path")?;
                        let position = args
                            .iter()
                            .position(|arg| arg == "-i")
                            .ok_or("missing SRMD input option")?;
                        if position + 1 >= args.len() {
                            return Err("missing SRMD input option value".into());
                        }
                        args[position + 1] = relative.to_owned();
                    }
                    if let Some(lease) = lease.as_ref() {
                        if assigned[index].is_none() {
                            assigned[index] = Some(lease.request(index, &child, job.timeout_ms)?);
                        }
                        let (gpu, tile) = assigned[index]
                            .as_ref()
                            .ok_or("missing SRMD GPU allocation")?;
                        let mut filtered = Vec::new();
                        let mut offset = 0;
                        while offset < args.len() {
                            if args[offset] == "-g" || args[offset] == "-t" {
                                if offset + 1 >= args.len() {
                                    return Err("missing SRMD GPU option value".into());
                                }
                                offset += 2;
                            } else {
                                filtered.push(args[offset].clone());
                                offset += 1;
                            }
                        }
                        filtered.extend(["-g".into(), gpu.clone(), "-t".into(), tile.clone()]);
                        args = filtered;
                    }
                    if index == 0 {
                        attempted += 1;
                    }
                    Ok(args)
                };
                crate::runtime::process::run_image_job_in_scope_with_allocator(
                    executable,
                    &working,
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
                || result.diagnostic.contains("staging cleanup failed")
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
        let cleanup_confirmed = !result.diagnostic.contains("cleanup was not confirmed")
            && !result.diagnostic.contains("cleanup unconfirmed")
            && !result.diagnostic.contains("staging cleanup failed")
            && (!result.started || result.finished);
        if engine == "srmd-cuda" && cleanup_confirmed {
            std::fs::remove_file(working.join("input.png"))
                .map_err(|error| format!("SRMD input cleanup failed: {error}"))?;
        }
        if !result.succeeded() {
            return Ok(
                json!({"succeeded": false, "cleanup_confirmed": cleanup_confirmed, "diagnostic": result.diagnostic}),
            );
        }
        let input = stages
            .last()
            .ok_or("SRMD image plan has no stages")?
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
        let finished = run_in_scope(
            Request::Finish {
                original: job.original.clone(),
                input,
                source,
                directory,
                scale,
                engine_scale: plan.scale,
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
