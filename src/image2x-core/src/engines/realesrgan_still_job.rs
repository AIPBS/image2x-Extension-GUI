//! Two-attempt Real-ESRGAN still-image job.
use crate::engines::realesrgan_plan::{self, RealEsrganPlanRequest};
use crate::image::image_media_request::ImageMediaRequest;
use crate::image::image_still::FinishStill;
use crate::ipc::frame_cancel::Cancellation;
use crate::ipc::protocol::ImageJobStage;
use serde::Deserialize;
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

#[derive(Debug, Deserialize)]
pub struct Job {
    pub plan: RealEsrganPlanRequest,
    pub finish: FinishStill,
    pub model: String,
    pub retry_count: u32,
    pub timeout_ms: u64,
    pub preprocess_enabled: bool,
    #[serde(default)]
    pub preprocess_alpha: bool,
}

#[derive(Debug, Deserialize)]
pub struct FullJob {
    pub original: String,
    pub preprocess: bool,
    pub alpha: bool,
    pub scale: f64,
    pub custom: Option<[i32; 2]>,
    pub denoise: i32,
    pub anime: Option<bool>,
    pub model_index: Option<usize>,
    pub style_index: Option<i32>,
    pub anime_model_index: Option<i32>,
    pub photo_model_index: Option<i32>,
    pub tta: bool,
    pub gpu: Option<String>,
    pub tile: i32,
    pub retry_count: Option<u32>,
    pub configured_retry_count: Option<i32>,
    pub force_retry_count: Option<i32>,
    pub timeout_ms: u64,
    pub aspect: String,
    pub format: String,
    pub quality: u32,
    pub auto_alpha: bool,
    pub reprocessing: bool,
    pub scale_label: Option<String>,
    pub scale_text: Option<String>,
    pub custom_label: Option<[String; 2]>,
}

struct AttemptDirectory {
    path: PathBuf,
    metadata: std::fs::Metadata,
}

impl AttemptDirectory {
    fn create() -> Result<Self, String> {
        static NEXT: AtomicU64 = AtomicU64::new(0);
        for _ in 0..1000 {
            let path = std::env::temp_dir().join(format!(
                "image2x-still-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            ));
            let mut builder = std::fs::DirBuilder::new();
            #[cfg(unix)]
            {
                use std::os::unix::fs::DirBuilderExt;
                builder.mode(0o700);
            }
            match builder.create(&path) {
                Ok(()) => {
                    let metadata = std::fs::symlink_metadata(&path).map_err(|error| {
                        format!("cannot inspect image staging {}: {error}", path.display())
                    })?;
                    return Ok(Self { path, metadata });
                }
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(error) => {
                    return Err(format!("cannot create image staging directory: {error}"))
                }
            }
        }
        Err("cannot reserve a unique image staging directory".into())
    }

    fn text(&self) -> Result<String, String> {
        self.path
            .to_str()
            .map(str::to_owned)
            .ok_or("invalid staging directory path".into())
    }

    #[cfg(unix)]
    fn cleanup_confirmed(&self) -> Result<(), String> {
        use std::os::unix::fs::MetadataExt;
        let current = std::fs::symlink_metadata(&self.path).map_err(|error| {
            format!("image staging retained at {}: {error}", self.path.display())
        })?;
        if !current.is_dir()
            || current.dev() != self.metadata.dev()
            || current.ino() != self.metadata.ino()
        {
            return Err(format!(
                "image staging ownership changed; retained at {}",
                self.path.display()
            ));
        }
        std::fs::remove_dir_all(&self.path)
            .map_err(|error| format!("image staging retained at {}: {error}", self.path.display()))
    }

    #[cfg(not(unix))]
    fn cleanup_confirmed(&self) -> Result<(), String> {
        Err(format!(
            "image staging ownership cannot be confirmed; retained at {}",
            self.path.display()
        ))
    }
}

pub(crate) fn run(id: &str, application: &Path, mut job: Job) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    let retry_signal =
        crate::engines::waifu2x_retry::Lease::register_for(id, "realesrgan-ncnn-vulkan")?;
    let retry_generation = retry_signal.current();
    run_in_scope(
        id,
        application,
        &cancel,
        &retry_signal,
        retry_generation,
        &mut job,
        false,
    )
}

pub(crate) fn run_full(id: &str, application: &Path, job: FullJob) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    let retry_signal =
        crate::engines::waifu2x_retry::Lease::register_for(id, "realesrgan-ncnn-vulkan")?;
    let retry_generation = retry_signal.current();
    let (anime, model_index) = if let Some(style) = job.style_index {
        let anime = style == 0;
        let selected = if anime {
            job.anime_model_index
        } else {
            job.photo_model_index
        };
        (
            anime,
            usize::try_from(selected.ok_or("missing Real-ESRGAN model selection")?)
                .map_err(|_| "invalid Real-ESRGAN model selection")?,
        )
    } else {
        (
            job.anime.ok_or("missing Real-ESRGAN style")?,
            job.model_index
                .ok_or("missing Real-ESRGAN model selection")?,
        )
    };
    let retry_count = match (job.configured_retry_count, job.force_retry_count) {
        (Some(configured), Some(forced)) => configured
            .checked_add(forced)
            .and_then(|value| value.checked_sub(1))
            .and_then(|value| u32::try_from(value).ok())
            .ok_or("invalid Real-ESRGAN retry count")?,
        (None, None) => job.retry_count.ok_or("missing Real-ESRGAN retry count")?,
        _ => return Err("incomplete Real-ESRGAN retry settings".into()),
    };
    let staging = AttemptDirectory::create()?;
    let prepared = crate::image::image_media::run_in_scope(
        ImageMediaRequest::Preprocess {
            input_path: job.original.clone(),
            directory: Some(staging.text()?),
            alpha: job.alpha || job.reprocessing,
            enabled: job.preprocess,
        },
        application,
        &cancel,
    )
    .map_err(|error| {
        format!(
            "{error}; image staging retained at {}",
            staging.path.display()
        )
    })?;
    let source = prepared["output_path"]
        .as_str()
        .ok_or("missing prepared image")?
        .to_owned();
    let (scale, custom) = if job.custom.is_some() || job.scale.fract() != 0.0 {
        let dimensions = crate::image::image_media::run_in_scope(
            ImageMediaRequest::Inspect {
                input_path: source.clone(),
            },
            application,
            &cancel,
        )?;
        let width = dimensions["width"]
            .as_i64()
            .and_then(|v| i32::try_from(v).ok())
            .ok_or("invalid image width")?;
        let height = dimensions["height"]
            .as_i64()
            .and_then(|v| i32::try_from(v).ok())
            .ok_or("invalid image height")?;
        let target = job.custom.map(|[w, h]| (h, w));
        let (h, w, ratio) = crate::image::resolution::scale_resolution(
            height,
            width,
            target,
            if target.is_none() {
                Some(job.scale)
            } else {
                None
            },
            false,
        )?;
        (ratio, Some((w, h)))
    } else {
        if !job.scale.is_finite() || job.scale < 1.0 || job.scale > i32::MAX as f64 {
            return Err("invalid image scale".into());
        }
        (job.scale as i32, None)
    };
    let names = crate::files::file_naming::image_names(
        &source,
        &job.original,
        scale,
        Some(job.denoise),
        custom,
    )
    .map_err(|error| error.to_string())?;
    let value = |name: &str| {
        names[name]
            .as_str()
            .map(str::to_owned)
            .ok_or_else(|| format!("missing image {name}"))
    };
    let plan = RealEsrganPlanRequest {
        input_path: source.clone(),
        directory: value("directory")?,
        base_name: value("base_name")?,
        extension: value("extension")?,
        scale,
        denoise: job.denoise,
        anime,
        model_index,
        tta: job.tta,
        gpu_on_demand: job.tta,
        gpu: job.gpu.filter(|value| value != "auto"),
        tile: job.tile,
        gpus: Vec::new(),
        gpu_cursor: 0,
    };
    let initial = realesrgan_plan::plan(&plan)?;
    let scale_label = match (
        job.custom_label,
        job.scale_text,
        job.scale_label,
        job.custom,
    ) {
        (Some([width, height]), _, _, _) => format!("{width}x{height}"),
        (None, Some(scale), _, _) => format!("{scale}x"),
        (None, None, Some(label), _) => label,
        (None, None, None, Some([width, height])) => format!("{width}x{height}"),
        _ => return Err("missing image scale label".into()),
    };
    let finish = FinishStill {
        original_path: job.original,
        prepared_path: source,
        output_path: String::new(),
        scale,
        actual_scale: initial.scale as i32,
        custom_width: custom.map(|v| v.0),
        custom_height: custom.map(|v| v.1),
        aspect: job.aspect,
        format: job.format,
        quality: job.quality,
        auto_alpha: job.auto_alpha,
        reprocessing: job.reprocessing,
        scale_label,
        denoise: job.denoise,
        final_output_path: None,
        work_directory: None,
    };
    let mut nested = Job {
        model: initial.model,
        plan,
        finish,
        retry_count,
        timeout_ms: job.timeout_ms,
        preprocess_enabled: job.preprocess,
        preprocess_alpha: job.alpha || job.reprocessing,
    };
    let result = run_in_scope(
        id,
        application,
        &cancel,
        &retry_signal,
        retry_generation,
        &mut nested,
        true,
    )
    .map_err(|error| {
        format!(
            "{error}; image staging retained at {}",
            staging.path.display()
        )
    })?;
    if let Err(error) = staging.cleanup_confirmed() {
        let mut result = result;
        result["diagnostic"] = error.into();
        return Ok(result);
    }
    Ok(result)
}

fn run_in_scope(
    id: &str,
    application: &Path,
    cancel: &Cancellation,
    retry_signal: &crate::engines::waifu2x_retry::Lease,
    mut retry_generation: u64,
    job: &mut Job,
    source_prepared: bool,
) -> Result<Value, String> {
    let runtime = crate::runtime::runtime_records(application)
        .into_iter()
        .find(|r| r.engine == "realesrgan-ncnn-vulkan" && r.available)
        .ok_or("Real-ESRGAN runtime is unavailable")?;
    if !crate::runtime::manifest::model_records(application)
        .iter()
        .any(|m| m.engine == "realesrgan-ncnn-vulkan" && m.name == job.model && m.available)
    {
        return Err("Real-ESRGAN model is unavailable".into());
    }
    if job.timeout_ms == 0 || job.retry_count > 100 {
        return Err("invalid Real-ESRGAN image job".into());
    }
    let initial = realesrgan_plan::plan(&job.plan)?;
    if initial.model != job.model
        || initial.scale as i32 != job.finish.actual_scale
        || job.plan.input_path != job.finish.prepared_path
    {
        return Err("image plan does not match the job".into());
    }
    let custom = match (job.finish.custom_width, job.finish.custom_height) {
        (Some(w), Some(h)) if w > 0 && h > 0 => Some((w, h)),
        (None, None) => None,
        _ => return Err("invalid custom image resolution".into()),
    };
    let mut attempt = AttemptDirectory::create()?;
    if !source_prepared && job.plan.input_path == job.finish.original_path {
        let prepared = crate::image::image_media::run_in_scope(
            ImageMediaRequest::Preprocess {
                input_path: job.finish.original_path.clone(),
                directory: Some(attempt.text()?),
                alpha: job.preprocess_alpha,
                enabled: job.preprocess_enabled,
            },
            application,
            cancel,
        )
        .map_err(|error| {
            format!(
                "{error}; image staging retained at {}",
                attempt.path.display()
            )
        })?;
        let path = prepared["output_path"]
            .as_str()
            .ok_or("missing preprocessed image")?
            .to_owned();
        job.finish.prepared_path = path.clone();
        job.plan.input_path = path;
    }
    // Naming uses the requested output directory, not the private staging directory.
    let logical_source = Path::new(&job.plan.directory).join(
        Path::new(&job.finish.original_path)
            .file_name()
            .ok_or("invalid original filename")?,
    );
    let logical_source = logical_source
        .to_str()
        .ok_or("invalid image output directory")?;
    let names = crate::files::file_naming::image_names(
        &job.finish.prepared_path,
        logical_source,
        job.finish.scale,
        Some(job.finish.denoise),
        custom,
    )
    .map_err(|e| e.to_string())?;
    let final_output = if custom.is_some() {
        names["custom_output"]
            .as_str()
            .ok_or("missing custom output")?
            .to_owned()
    } else if job.finish.scale != job.finish.actual_scale {
        names["output"]
            .as_str()
            .ok_or("missing image output")?
            .to_owned()
    } else {
        names["output"]
            .as_str()
            .ok_or("missing image output")?
            .to_owned()
    };
    job.plan.base_name = names["base_name"]
        .as_str()
        .ok_or("missing image name")?
        .into();
    job.plan.extension = names["extension"]
        .as_str()
        .ok_or("missing image extension")?
        .into();
    job.finish.final_output_path = Some(final_output);
    job.finish.work_directory = Some(attempt.text()?);
    job.plan.directory = attempt.text()?;
    let staged = realesrgan_plan::plan(&job.plan)?;
    let mut stages: Vec<ImageJobStage> = staged
        .stages
        .into_iter()
        .map(|stage| ImageJobStage {
            input_path: stage.input_path,
            output_path: stage.output_path,
            args: stage.args,
        })
        .collect();
    job.finish.output_path = stages
        .last()
        .ok_or("image has no passes")?
        .output_path
        .clone();
    let mut retried = false;
    loop {
        let mut assigned: Vec<Option<Vec<String>>> = vec![None; stages.len()];
        let mut attempts_left = u64::from(job.retry_count) + 1;
        let result = loop {
            let child = cancel.interruptible(retry_signal.generation.clone(), retry_generation);
            let mut attempted = 0u64;
            let result = {
                let mut prepare =
                    |index: usize, stage: &ImageJobStage| -> Result<Vec<String>, String> {
                        if job.plan.tta && job.plan.gpu_on_demand && assigned[index].is_none() {
                            let device = crate::engines::waifu2x_gpu::allocate(id, 1, &child)?
                                .into_iter()
                                .next()
                                .ok_or("missing Real-ESRGAN GPU allocation")?;
                            let gpu = device
                                .gpu
                                .filter(|value| !value.is_empty())
                                .ok_or("missing Real-ESRGAN GPU")?;
                            assigned[index] =
                                Some(vec!["-g".into(), gpu, "-t".into(), device.tile.to_string()]);
                        }
                        let mut args = stage.args.clone();
                        if let Some(options) = &assigned[index] {
                            args.extend(options.iter().cloned());
                        }
                        if index == 0 {
                            attempted += 1;
                        }
                        Ok(args)
                    };
                crate::runtime::process::run_image_job_in_scope_with_allocator(
                    runtime.executable.to_string_lossy().as_ref(),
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
        if !result.succeeded() {
            return Err(format!(
                "Real-ESRGAN image processing failed: {}",
                result.diagnostic
            ));
        }
        let finished = crate::image::image_media::run_in_scope(
            ImageMediaRequest::FinishStill {
                request: job.finish.clone(),
            },
            application,
            &cancel,
        )?;
        if finished["retry_alpha"].as_bool() != Some(true) {
            if cancel.try_complete()? {
                return Err("image job cancelled".into());
            }
            if let Err(error) = attempt.cleanup_confirmed() {
                return Ok(
                    json!({"output_path": finished["output_path"], "retried_alpha": retried,
                    "diagnostic": error}),
                );
            }
            return Ok(json!({"output_path": finished["output_path"], "retried_alpha": retried}));
        }
        if retried {
            return Err("unexpected repeated alpha retry".into());
        }
        retried = true;
        attempt.cleanup_confirmed()?;
        let retry_attempt = AttemptDirectory::create()?;
        let prepared = crate::image::image_media::run_in_scope(
            ImageMediaRequest::Preprocess {
                input_path: job.finish.original_path.clone(),
                directory: Some(retry_attempt.text()?),
                alpha: true,
                enabled: job.preprocess_enabled,
            },
            application,
            &cancel,
        )?;
        let path = prepared["output_path"]
            .as_str()
            .ok_or("missing preprocessed image")?
            .to_owned();
        let names = crate::files::file_naming::image_names(
            &path,
            &path,
            job.finish.scale,
            Some(job.finish.denoise),
            None,
        )
        .map_err(|e| e.to_string())?;
        job.plan.input_path = path.clone();
        job.plan.directory = retry_attempt.text()?;
        job.plan.base_name = names["base_name"]
            .as_str()
            .ok_or("missing image name")?
            .into();
        job.plan.extension = names["extension"]
            .as_str()
            .ok_or("missing image extension")?
            .into();
        let plan = realesrgan_plan::plan(&job.plan)?;
        if plan.model != job.model {
            return Err("retry model changed".into());
        }
        job.finish.prepared_path = path;
        job.finish.work_directory = Some(retry_attempt.text()?);
        attempt = retry_attempt;
        job.plan.directory = attempt.text()?;
        job.finish.actual_scale = plan.scale as i32;
        job.finish.reprocessing = true;
        stages = plan
            .stages
            .into_iter()
            .map(|stage| ImageJobStage {
                input_path: stage.input_path,
                output_path: stage.output_path,
                args: stage.args,
            })
            .collect();
        job.finish.output_path = stages
            .last()
            .ok_or("retry has no passes")?
            .output_path
            .clone();
    }
}
