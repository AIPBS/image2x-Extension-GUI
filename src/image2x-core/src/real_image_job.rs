//! Real-CUGAN and RealSR still-image jobs with one cancellation lifetime.
use std::path::Path;
use serde::Deserialize;
use serde_json::{json, Value};
use crate::frame_cancel::Cancellation;
use crate::protocol::ImageJobStage;
use crate::waifu2x_image::{run_real_in_scope, Request};

#[derive(Debug, Deserialize)]
pub struct Job {
    original: String,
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
    tile: String,
    timeout_ms: u64,
    retry_count: u32,
    aspect: String,
    format: String,
    quality: u32,
    auto_alpha: bool,
    check_alpha: bool,
    scale_text: Option<String>,
    custom_label: Option<[String; 2]>,
    scale_label: Option<String>,
    source_has_alpha: Option<bool>,
}

fn field<'a>(value: &'a Value, key: &str) -> Result<&'a str, String> {
    value.get(key).and_then(Value::as_str).ok_or_else(|| format!("missing image {key}"))
}

pub(crate) fn run(id: &str, job: Job, application: &Path) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    let is_cugan = match job.engine.as_str() {
        "realcugan-ncnn-vulkan" => true,
        "realsr-ncnn-vulkan" => false,
        _ => return Err("unsupported Real image engine".into()),
    };
    let runtime = crate::runtime::runtime_records(application).into_iter()
        .find(|record| record.engine == job.engine && record.available)
        .ok_or("image runtime is unavailable")?;
    let executable = runtime.executable.to_str().ok_or("invalid image executable path")?;
    let scale_label = match (&job.custom_label, &job.scale_text, &job.scale_label) {
        (Some([width, height]), _, _) => format!("{width}x{height}"),
        (None, Some(scale), _) => format!("{scale}x"),
        (None, None, Some(label)) => label.clone(),
        _ => return Err("missing image scale label".into()),
    };
    let lease = if job.multi_gpu { Some(crate::srmd_gpu::Lease::register(id)?) } else { None };
    for attempt in 0..2 {
        if cancel.is_cancelled() { return Err("image job cancelled".into()); }
        let directory = if attempt == 0 { job.directory.clone() } else {
            let path = Path::new(&job.directory).join("alpha-retry");
            std::fs::create_dir(&path).map_err(|e| format!("alpha retry staging: {e}"))?;
            path.to_str().ok_or("invalid alpha retry staging path")?.to_owned()
        };
        let prepared = run_real_in_scope(Request::Prepare {
            original: job.original.clone(), directory: directory.clone(),
            preprocess: job.preprocess, alpha: job.alpha || attempt == 1,
            scale: job.scale, custom: job.custom, denoise: job.denoise,
        }, application, &cancel, !is_cugan)?;
        let source = field(&prepared, "source")?.to_owned();
        let scale = prepared["scale"].as_i64().and_then(|v| i32::try_from(v).ok()).ok_or("invalid image scale")?;
        let custom = if prepared["custom"].as_bool().ok_or("invalid custom resolution")? {
            Some([
                prepared["width"].as_i64().and_then(|v| i32::try_from(v).ok()).ok_or("invalid width")?,
                prepared["height"].as_i64().and_then(|v| i32::try_from(v).ok()).ok_or("invalid height")?,
            ])
        } else { None };
        let names = &prepared["names"];
        let base = field(names, "base_name")?.to_owned();
        let extension = field(names, "extension")?.to_owned();
        let (engine_scale, model, plan) = if is_cugan {
            let plan = crate::realcugan_plan::plan(&crate::realcugan_plan::RealcuganPlanRequest {
                input_path: source.clone(), directory: directory.clone(), base_name: base,
                extension, scale, denoise: job.denoise, always_use_2x: job.always_use_2x,
                settings: Some(crate::realcugan_plan::RealcuganSettings {
                    variant: job.variant, multi_gpu: job.multi_gpu, tta: Some(job.tta),
                    devices: vec![crate::realcugan_plan::RealcuganDevice { gpu: job.gpu.clone(), tile: job.tile.clone() }],
                }),
            })?;
            (plan.scale, plan.model.ok_or("missing Real-CUGAN model")?, plan.stages)
        } else {
            let plan = crate::realsr_plan::plan(&crate::realsr_plan::RealsrPlanRequest {
                input_path: source.clone(), directory: directory.clone(), base_name: base,
                extension, scale, settings: Some(crate::realsr_plan::RealsrSettings {
                    variant: job.variant, engine_directory: runtime.directory.to_str().ok_or("invalid runtime path")?.to_owned(),
                    tta: job.tta, multi_gpu: job.multi_gpu,
                    devices: vec![crate::realsr_plan::RealsrDevice { gpu: job.gpu.clone(), tile: job.tile.clone() }],
                }),
            })?;
            (plan.scale, plan.model.ok_or("missing RealSR model")?, plan.stages)
        };
        if !crate::manifest::model_records(application).into_iter()
            .any(|record| record.name == model && record.engine == job.engine && record.available) {
            return Err(format!("model is unavailable: {model}"));
        }
        let stages: Vec<ImageJobStage> = plan.into_iter().map(|stage| ImageJobStage {
            input_path: stage.input_path, output_path: stage.output_path, args: stage.args,
        }).collect();
        let result = crate::process::run_srmd_job_in_scope(
            executable, &runtime.directory, &stages, job.timeout_ms, job.retry_count, &cancel, lease.as_ref(),
        );
        if !result.succeeded() {
            let cleanup_confirmed = !result.diagnostic.contains("cleanup was not confirmed")
                && (!result.started || result.finished);
            return Ok(json!({"succeeded": false, "cleanup_confirmed": cleanup_confirmed, "diagnostic": result.diagnostic}));
        }
        let input = stages.last().ok_or("image plan has no stages")?.output_path.clone();
        let output = field(names, if custom.is_some() { "custom_output" } else { "output" })?.to_owned();
        let finished = run_real_in_scope(Request::Finish {
            original: job.original.clone(), input, source, directory, scale, engine_scale,
            custom, aspect: job.aspect.clone(), output, format: job.format.clone(),
            quality: job.quality, auto_alpha: job.auto_alpha,
            check_alpha: job.check_alpha && attempt == 0, scale_label: scale_label.clone(),
            denoise: job.denoise, source_has_alpha: job.source_has_alpha,
        }, application, &cancel, !is_cugan)?;
        if finished["retry_alpha"].as_bool().ok_or("invalid alpha retry decision")? { continue; }
        return Ok(json!({"succeeded": true, "cleanup_confirmed": true,
            "output_path": field(&finished, "output_path")?, "alpha_reprocessed": attempt == 1}));
    }
    Err("alpha retry did not complete".into())
}
