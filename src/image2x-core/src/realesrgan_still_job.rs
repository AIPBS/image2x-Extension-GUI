//! Two-attempt Real-ESRGAN still-image job.
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use serde::Deserialize;
use serde_json::{json, Value};
use crate::frame_cancel::Cancellation;
use crate::image_media_request::ImageMediaRequest;
use crate::image_still::FinishStill;
use crate::protocol::ImageJobStage;
use crate::realesrgan_plan::{self, RealEsrganPlanRequest};

#[derive(Debug, Deserialize)]
pub struct Job {
    pub plan: RealEsrganPlanRequest,
    pub finish: FinishStill,
    pub model: String,
    pub retry_count: u32,
    pub timeout_ms: u64,
    pub preprocess_enabled: bool,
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
                "image2x-still-{}-{}", std::process::id(), NEXT.fetch_add(1, Ordering::Relaxed)
            ));
            let mut builder = std::fs::DirBuilder::new();
            #[cfg(unix)]
            {
                use std::os::unix::fs::DirBuilderExt;
                builder.mode(0o700);
            }
            match builder.create(&path) {
                Ok(()) => {
                    let metadata = std::fs::symlink_metadata(&path)
                        .map_err(|error| format!("cannot inspect image staging {}: {error}", path.display()))?;
                    return Ok(Self { path, metadata });
                }
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(format!("cannot create image staging directory: {error}")),
            }
        }
        Err("cannot reserve a unique image staging directory".into())
    }

    fn text(&self) -> Result<String, String> {
        self.path.to_str().map(str::to_owned).ok_or("invalid staging directory path".into())
    }

    #[cfg(unix)]
    fn cleanup_confirmed(&self) -> Result<(), String> {
        use std::os::unix::fs::MetadataExt;
        let current = std::fs::symlink_metadata(&self.path)
            .map_err(|error| format!("image staging retained at {}: {error}", self.path.display()))?;
        if !current.is_dir() || current.dev() != self.metadata.dev() || current.ino() != self.metadata.ino() {
            return Err(format!("image staging ownership changed; retained at {}", self.path.display()));
        }
        std::fs::remove_dir_all(&self.path)
            .map_err(|error| format!("image staging retained at {}: {error}", self.path.display()))
    }

    #[cfg(not(unix))]
    fn cleanup_confirmed(&self) -> Result<(), String> {
        Err(format!("image staging ownership cannot be confirmed; retained at {}", self.path.display()))
    }
}

pub(crate) fn run(id: &str, application: &Path, mut job: Job) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    let runtime = crate::runtime::runtime_records(application).into_iter()
        .find(|r| r.engine == "realesrgan-ncnn-vulkan" && r.available)
        .ok_or("Real-ESRGAN runtime is unavailable")?;
    if !crate::manifest::model_records(application).iter()
        .any(|m| m.engine == "realesrgan-ncnn-vulkan" && m.name == job.model && m.available)
    {
        return Err("Real-ESRGAN model is unavailable".into());
    }
    if job.timeout_ms == 0 || job.retry_count > 100 {
        return Err("invalid Real-ESRGAN image job".into());
    }
    let initial = realesrgan_plan::plan(&job.plan)?;
    if initial.model != job.model || initial.scale as i32 != job.finish.actual_scale
        || job.plan.input_path != job.finish.prepared_path
    {
        return Err("image plan does not match the job".into());
    }
    let custom = match (job.finish.custom_width, job.finish.custom_height) {
        (Some(w), Some(h)) if w > 0 && h > 0 => Some((w, h)),
        (None, None) => None,
        _ => return Err("invalid custom image resolution".into()),
    };
    let names = crate::file_naming::image_names(
        &job.finish.prepared_path, &job.finish.prepared_path, job.finish.scale,
        Some(job.finish.denoise), custom,
    ).map_err(|e| e.to_string())?;
    let final_output = if custom.is_some() {
        names["custom_output"].as_str().ok_or("missing custom output")?.to_owned()
    } else if job.finish.scale != job.finish.actual_scale {
        names["output"].as_str().ok_or("missing image output")?.to_owned()
    } else {
        initial.stages.last().ok_or("image has no passes")?.output_path.clone()
    };
    let mut attempt = AttemptDirectory::create()?;
    job.finish.final_output_path = Some(final_output);
    job.finish.work_directory = Some(attempt.text()?);
    job.plan.directory = attempt.text()?;
    let staged = realesrgan_plan::plan(&job.plan)?;
    let mut stages: Vec<ImageJobStage> = staged.stages.into_iter().map(|stage| ImageJobStage {
        input_path: stage.input_path, output_path: stage.output_path, args: stage.args,
    }).collect();
    job.finish.output_path = stages.last().ok_or("image has no passes")?.output_path.clone();
    let mut retried = false;
    loop {
        let mut assigned: Vec<Option<Vec<String>>> = vec![None; stages.len()];
        let mut prepare = |index: usize, stage: &ImageJobStage| -> Result<Vec<String>, String> {
            if !job.plan.tta || !job.plan.gpu_on_demand { return Ok(stage.args.clone()); }
            if assigned[index].is_none() {
                let device = crate::waifu2x_gpu::allocate(id, 1, &cancel)?
                    .into_iter().next().ok_or("missing Real-ESRGAN GPU allocation")?;
                let gpu = device.gpu.filter(|value| !value.is_empty())
                    .ok_or("missing Real-ESRGAN GPU")?;
                assigned[index] = Some(vec!["-g".into(), gpu, "-t".into(), device.tile.to_string()]);
            }
            let mut args = stage.args.clone();
            args.extend(assigned[index].as_ref().ok_or("missing Real-ESRGAN GPU allocation")?.iter().cloned());
            Ok(args)
        };
        let result = if job.plan.tta && job.plan.gpu_on_demand {
            crate::process::run_image_job_in_scope_with_allocator(
                runtime.executable.to_string_lossy().as_ref(), &runtime.directory,
                &stages, job.timeout_ms, job.retry_count, &cancel, Some(&mut prepare),
            )
        } else {
            crate::process::run_image_job_in_scope(
                runtime.executable.to_string_lossy().as_ref(), &runtime.directory,
                &stages, job.timeout_ms, job.retry_count, &cancel,
            )
        };
        if !result.succeeded() {
            return Err(format!("Real-ESRGAN image processing failed: {}", result.diagnostic));
        }
        let finished = crate::image_media::run_in_scope(
            ImageMediaRequest::FinishStill { request: job.finish.clone() },
            application, &cancel,
        )?;
        if finished["retry_alpha"].as_bool() != Some(true) {
            if cancel.try_complete()? { return Err("image job cancelled".into()); }
            if let Err(error) = attempt.cleanup_confirmed() {
                return Ok(json!({"output_path": finished["output_path"], "retried_alpha": retried,
                    "diagnostic": error}));
            }
            return Ok(json!({"output_path": finished["output_path"], "retried_alpha": retried}));
        }
        if retried { return Err("unexpected repeated alpha retry".into()); }
        retried = true;
        attempt.cleanup_confirmed()?;
        let retry_attempt = AttemptDirectory::create()?;
        let prepared = crate::image_media::run_in_scope(
            ImageMediaRequest::Preprocess {
                input_path: job.finish.original_path.clone(), directory: Some(retry_attempt.text()?),
                alpha: true, enabled: job.preprocess_enabled,
            }, application, &cancel,
        )?;
        let path = prepared["output_path"].as_str().ok_or("missing preprocessed image")?.to_owned();
        let names = crate::file_naming::image_names(&path, &path, job.finish.scale,
            Some(job.finish.denoise), None).map_err(|e| e.to_string())?;
        job.plan.input_path = path.clone();
        job.plan.directory = retry_attempt.text()?;
        job.plan.base_name = names["base_name"].as_str().ok_or("missing image name")?.into();
        job.plan.extension = names["extension"].as_str().ok_or("missing image extension")?.into();
        let plan = realesrgan_plan::plan(&job.plan)?;
        if plan.model != job.model { return Err("retry model changed".into()); }
        job.finish.prepared_path = path;
        job.finish.work_directory = Some(retry_attempt.text()?);
        attempt = retry_attempt;
        job.plan.directory = attempt.text()?;
        job.finish.actual_scale = plan.scale as i32;
        job.finish.reprocessing = true;
        stages = plan.stages.into_iter().map(|stage| ImageJobStage {
            input_path: stage.input_path, output_path: stage.output_path, args: stage.args,
        }).collect();
        job.finish.output_path = stages.last().ok_or("retry has no passes")?.output_path.clone();
    }
}
