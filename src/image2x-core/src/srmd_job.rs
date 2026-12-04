//! SRMD still-image attempts under one cancellation and staging lifetime.
use std::path::Path;
use serde::Deserialize;
use serde_json::{json, Value};
use crate::frame_cancel::Cancellation;
use crate::srmd_plan::{SrmdDevice, SrmdPlanRequest};
use crate::waifu2x_image::{run_in_scope, Request};

#[derive(Debug, Deserialize)]
pub struct Job {
    original: String,
    directory: Option<String>,
    preprocess: bool,
    alpha: bool,
    scale: f64,
    custom: Option<[i32; 2]>,
    denoise: i32,
    tta: bool,
    multi_gpu: bool,
    gpu: Option<String>,
    tile: i32,
    timeout_ms: u64,
    retry_count: u32,
    aspect: String,
    format: String,
    quality: u32,
    auto_alpha: bool,
    check_alpha: bool,
    scale_label: Option<String>,
    scale_text: Option<String>,
    custom_label: Option<[String; 2]>,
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
    value.get(key).and_then(Value::as_str).ok_or_else(|| format!("missing image {key}"))
}

pub(crate) fn run(id: &str, job: Job, application: &Path) -> Result<Value, String> {
    if let Some(directory) = &job.directory {
        return run_in_workspace(id, &job, application, directory);
    }
    let workspace = crate::srmd_workspace::Workspace::create(&job.original)?;
    let directory = workspace.path().to_str().ok_or("invalid image staging path")?;
    let result = run_in_workspace(id, &job, application, directory);
    match result {
        Ok(mut value) => {
            if value["cleanup_confirmed"].as_bool() == Some(true) {
                if let Err(error) = workspace.cleanup() {
                    value["diagnostic"] = error.into();
                }
            } else {
                value["diagnostic"] = format!(
                    "{}; image staging retained at {}", value["diagnostic"].as_str().unwrap_or(""),
                    workspace.path().display()
                ).into();
            }
            Ok(value)
        }
        Err(error) => Err(format!("{error}; image staging retained at {}", workspace.path().display())),
    }
}

fn run_in_workspace(id: &str, job: &Job, application: &Path, workspace: &str) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    let scale_label = match (&job.custom_label, &job.scale_text, &job.scale_label) {
        (Some([width, height]), _, _) => format!("{width}x{height}"),
        (None, Some(scale), _) => format!("{scale}x"),
        (None, None, Some(label)) => label.clone(),
        _ => return Err("missing image scale label".into()),
    };
    let runtime = crate::runtime::runtime_records(application).into_iter()
        .find(|record| record.engine == "srmd-ncnn-vulkan" && record.available)
        .ok_or("SRMD runtime is unavailable")?;
    if !crate::manifest::model_records(application).into_iter()
        .any(|record| record.name == "srmd" && record.engine == "srmd-ncnn-vulkan" && record.available) {
        return Err("SRMD model is unavailable".into());
    }
    let executable = runtime.executable.to_str().ok_or("invalid SRMD executable path")?;
    let model = runtime.directory.join("models-srmd");
    let model = model.to_str().ok_or("invalid SRMD model path")?;
    let lease = if job.multi_gpu { Some(crate::srmd_gpu::Lease::register(id)?) } else { None };
    let retry_signal = crate::srmd_retry::Lease::register(id)?;
    let mut retry_generation = retry_signal.current();
    for attempt in 0..2 {
        if cancel.is_cancelled() { return Err("image job cancelled".into()); }
        let directory = if attempt == 0 { workspace.to_owned() } else {
            let path = Path::new(workspace).join("alpha-retry");
            std::fs::create_dir(&path).map_err(|e| format!("alpha retry staging: {e}"))?;
            path.to_str().ok_or("invalid alpha retry directory")?.to_owned()
        };
        let prepared = run_in_scope(Request::Prepare {
            original: job.original.clone(), directory: directory.clone(),
            preprocess: job.preprocess, alpha: job.alpha || attempt == 1,
            scale: job.scale, custom: job.custom, denoise: job.denoise,
        }, application, &cancel)?;
        let source = field(&prepared, "source")?.to_owned();
        let scale = prepared["scale"].as_i64().and_then(|n| i32::try_from(n).ok()).ok_or("invalid image scale")?;
        let custom = if prepared["custom"].as_bool().ok_or("invalid custom resolution")? {
            Some([
                prepared["width"].as_i64().and_then(|n| i32::try_from(n).ok()).ok_or("invalid width")?,
                prepared["height"].as_i64().and_then(|n| i32::try_from(n).ok()).ok_or("invalid height")?,
            ])
        } else { None };
        let names = &prepared["names"];
        let plan = crate::srmd_plan::plan(&SrmdPlanRequest {
            input_path: source.clone(), directory: directory.clone(),
            base_name: field(names, "base_name")?.to_owned(),
            extension: field(names, "extension")?.to_owned(),
            scale, denoise: job.denoise, model_path: model.to_owned(), tta: job.tta,
            devices: vec![SrmdDevice { gpu: job.gpu.clone(), tile: job.tile }],
        })?;
        let stages: Vec<crate::protocol::ImageJobStage> = plan.stages.into_iter().map(|stage| crate::protocol::ImageJobStage {
            input_path: stage.input_path, output_path: stage.output_path, args: stage.args,
        }).collect();
        let mut assigned = vec![None; stages.len()];
        let mut attempts_left = u64::from(job.retry_count) + 1;
        let result = loop {
            let child = cancel.interruptible(retry_signal.generation.clone(), retry_generation);
            let mut attempted = 0u64;
            let result = {
                let mut prepare = |index: usize, stage: &crate::protocol::ImageJobStage| -> Result<Vec<String>, String> {
                    let mut args = stage.args.clone();
                    if let Some(lease) = lease.as_ref() {
                        if assigned[index].is_none() {
                            assigned[index] = Some(lease.request(index, &child, job.timeout_ms)?);
                        }
                        let (gpu, tile) = assigned[index].as_ref().ok_or("missing SRMD GPU allocation")?;
                        let mut filtered = Vec::new();
                        let mut offset = 0;
                        while offset < args.len() {
                            if args[offset] == "-g" || args[offset] == "-t" {
                                if offset + 1 >= args.len() { return Err("missing SRMD GPU option value".into()); }
                                offset += 2;
                            } else {
                                filtered.push(args[offset].clone());
                                offset += 1;
                            }
                        }
                        filtered.extend(["-g".into(), gpu.clone(), "-t".into(), tile.clone()]);
                        args = filtered;
                    }
                    if index == 0 { attempted += 1; }
                    Ok(args)
                };
                crate::process::run_image_job_in_scope_with_allocator(
                    executable, &runtime.directory, &stages, job.timeout_ms,
                    attempts_left.saturating_sub(1).min(u64::from(u32::MAX)) as u32,
                    &child, Some(&mut prepare),
                )
            };
            let next = retry_signal.current();
            if result.succeeded() || cancel.is_cancelled() || next == retry_generation
                || result.diagnostic.contains("cleanup unconfirmed")
                || result.diagnostic.contains("cleanup was not confirmed")
                || result.diagnostic.contains("staging cleanup failed")
                || (result.started && !result.finished)
            {
                retry_generation = next;
                break result;
            }
            attempts_left = attempts_left.saturating_sub(attempted)
                .saturating_add(next.saturating_sub(retry_generation)).max(1);
            retry_generation = next;
        };
        if !result.succeeded() {
            let cleanup_confirmed = !result.diagnostic.contains("cleanup was not confirmed")
                && !result.diagnostic.contains("cleanup unconfirmed")
                && !result.diagnostic.contains("staging cleanup failed")
                && (!result.started || result.finished);
            return Ok(json!({"succeeded": false, "cleanup_confirmed": cleanup_confirmed, "diagnostic": result.diagnostic}));
        }
        let input = stages.last().ok_or("SRMD image plan has no stages")?.output_path.clone();
        let output = field(names, if custom.is_some() { "custom_output" } else { "output" })?.to_owned();
        let finished = run_in_scope(Request::Finish {
            original: job.original.clone(), input, source, directory,
            scale, engine_scale: plan.scale, custom, aspect: job.aspect.clone(), output,
            format: job.format.clone(), quality: job.quality, auto_alpha: job.auto_alpha,
            check_alpha: job.check_alpha && attempt == 0, scale_label: scale_label.clone(),
            denoise: job.denoise, source_has_alpha: job.source_has_alpha,
        }, application, &cancel)?;
        if finished["retry_alpha"].as_bool().ok_or("invalid alpha retry decision")? { continue; }
        return Ok(json!({"succeeded": true, "cleanup_confirmed": true,
            "output_path": field(&finished, "output_path")?, "alpha_reprocessed": attempt == 1}));
    }
    Err("alpha retry did not complete".into())
}
