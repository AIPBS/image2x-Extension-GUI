//! Typed Anime4K still-image invocation.
use crate::ipc::cancel::frames::Cancellation;
use crate::ipc::protocol::ImageJobStage;
use crate::runtime::process::{run_image_job_in_scope, ProcessResult};
use serde::{Deserialize, Serialize};
use std::path::Path;
use std::time::{Duration, Instant};

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum GpgpuModel {
    Opencl,
    Cuda,
}
#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Gpu {
    pub platform_id: u32,
    pub device_id: u32,
}
#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Settings {
    pub fast_mode: bool,
    pub gpu_mode: bool,
    #[serde(deserialize_with = "gpgpu_model")]
    pub gpgpu_model: GpgpuModel,
    pub opencl_parallel_io: bool,
    pub opencl_command_queues: u32,
    pub acnet: bool,
    pub hdn_mode: bool,
    #[serde(default)]
    pub preserve_alpha: bool,
    pub passes: u32,
    pub push_color_count: u32,
    pub push_color_strength: f64,
    pub push_gradient_strength: f64,
    pub pre_processing_filters: Option<u8>,
    pub post_processing_filters: Option<u8>,
    pub gpu: Option<Gpu>,
}

fn gpgpu_model<'de, D: serde::Deserializer<'de>>(deserializer: D) -> Result<GpgpuModel, D::Error> {
    let value = String::deserialize(deserializer)?;
    match value.trim().to_lowercase().as_str() {
        "opencl" => Ok(GpgpuModel::Opencl),
        "cuda" => Ok(GpgpuModel::Cuda),
        _ => Err(serde::de::Error::custom("invalid Anime4K GPU backend")),
    }
}
#[derive(Debug, Deserialize)]
pub struct ImageRequest {
    pub input_path: String,
    pub output_path: String,
    pub scale: u32,
    pub denoise: i32,
    pub settings: Settings,
    pub timeout_ms: u64,
    #[serde(default)]
    pub retry_count: u32,
}

pub(crate) fn plan(job: &ImageRequest) -> Result<ImageJobStage, String> {
    let s = &job.settings;
    if job.input_path.is_empty() || job.output_path.is_empty() || job.scale == 0 {
        return Err("invalid Anime4K image paths or scale".into());
    }
    if !s.push_color_strength.is_finite()
        || !s.push_gradient_strength.is_finite()
        || s.pre_processing_filters.is_some_and(|mask| mask > 127)
        || s.post_processing_filters.is_some_and(|mask| mask > 127)
    {
        return Err("invalid Anime4K image settings".into());
    }
    let mut args = vec![
        "-i".into(),
        job.input_path.clone(),
        "-o".into(),
        job.output_path.clone(),
        "-z".into(),
        job.scale.to_string(),
    ];
    if s.acnet && s.hdn_mode && (1..=3).contains(&job.denoise) {
        args.extend(["-L".into(), job.denoise.to_string()]);
    }
    if s.fast_mode {
        args.push("-f".into());
    }
    if s.gpu_mode {
        args.push("-q".into());
        args.extend([
            "-M".into(),
            match s.gpgpu_model {
                GpgpuModel::Opencl => "opencl",
                GpgpuModel::Cuda => "cuda",
            }
            .into(),
        ]);
        if matches!(s.gpgpu_model, GpgpuModel::Opencl) {
            if s.opencl_parallel_io {
                args.push("-P".into());
            }
            args.extend(["-Q".into(), s.opencl_command_queues.to_string()]);
        }
    }
    if s.acnet {
        args.push("-w".into());
        if s.hdn_mode {
            args.push("-H".into());
        }
    } else {
        args.extend([
            "-p".into(),
            s.passes.to_string(),
            "-n".into(),
            s.push_color_count.to_string(),
            "-c".into(),
            format!("{:.2}", s.push_color_strength),
            "-g".into(),
            format!("{:.2}", s.push_gradient_strength),
        ]);
        if let Some(mask) = s.pre_processing_filters {
            args.extend([
                "-b".into(),
                "-r".into(),
                if mask == 0 { 4 } else { mask }.to_string(),
            ]);
        }
        if let Some(mask) = s.post_processing_filters {
            args.extend([
                "-a".into(),
                "-e".into(),
                if mask == 0 { 4 } else { mask }.to_string(),
            ]);
        }
    }
    if s.preserve_alpha {
        args.push("-A".into());
    }
    if s.gpu_mode {
        if let Some(gpu) = &s.gpu {
            args.extend([
                "-h".into(),
                gpu.platform_id.to_string(),
                "-d".into(),
                gpu.device_id.to_string(),
            ]);
        }
    }
    Ok(ImageJobStage {
        input_path: job.input_path.clone(),
        output_path: job.output_path.clone(),
        args,
    })
}

pub(crate) fn run(
    application: &Path,
    id: &str,
    job: &ImageRequest,
) -> Result<(ProcessResult, u32), String> {
    let cancellation = Cancellation::register(id)?;
    let (mut result, attempts) = match plan(job) {
        Err(message) => (failure(message), 0),
        Ok(stage) => match crate::runtime::runtime_records(application)
            .into_iter()
            .find(|record| record.engine == "anime4k" && record.available)
        {
            None => (failure("Anime4K runtime is unavailable".into()), 0),
            Some(runtime) => match runtime.executable.to_str() {
                Some(program) => run_attempts(
                    program,
                    &runtime.directory,
                    stage,
                    job.timeout_ms,
                    job.retry_count,
                    &cancellation,
                    &mut None,
                ),
                None => (failure("Anime4K executable path is not UTF-8".into()), 0),
            },
        },
    };
    if result.diagnostic.contains("cleanup was not confirmed")
        || result.diagnostic.contains("cleanup unconfirmed")
    {
        result.finished = false;
    } else if !result.started {
        result.finished = true;
    }
    if cancellation.try_complete()? {
        result.output_valid = false;
        if !result.diagnostic.contains("cancelled") {
            result.diagnostic = format!("image job cancelled; {}", result.diagnostic);
        }
    }
    Ok((result, attempts))
}

/// A forced retry signalled while the job runs; the core owns its count.
pub(crate) struct ForcedRetry {
    generation: std::sync::Arc<std::sync::atomic::AtomicU64>,
    current: u64,
}

impl ForcedRetry {
    pub(crate) fn new(generation: &std::sync::Arc<std::sync::atomic::AtomicU64>) -> Self {
        Self {
            generation: std::sync::Arc::clone(generation),
            current: generation.load(std::sync::atomic::Ordering::Acquire),
        }
    }

    /// Forced retries accepted since the last attempt.
    fn accepted(&mut self) -> Option<u64> {
        let next = self.generation.load(std::sync::atomic::Ordering::Acquire);
        let accepted = next.saturating_sub(self.current);
        self.current = next;
        (accepted > 0).then_some(accepted)
    }

    fn pending(&self) -> bool {
        self.generation.load(std::sync::atomic::Ordering::Acquire) != self.current
    }
}

fn charges(forced: &mut Option<ForcedRetry>, attempts_left: &mut u64, spent: &mut u64) -> bool {
    // A forced retry pays for the attempts already spent and adds its own.
    let Some(accepted) = forced.as_mut().and_then(ForcedRetry::accepted) else {
        return false;
    };
    *attempts_left = (*attempts_left)
        .saturating_sub(*spent)
        .saturating_add(accepted)
        .max(1);
    *spent = 0;
    true
}

fn attempts(spent: u64) -> u32 {
    u32::try_from(spent).unwrap_or(u32::MAX)
}

pub(crate) fn run_attempts(
    program: &str,
    cwd: &Path,
    stage: ImageJobStage,
    timeout_ms: u64,
    retry_count: u32,
    cancellation: &Cancellation,
    forced: &mut Option<ForcedRetry>,
) -> (ProcessResult, u32) {
    let mut attempts_left = u64::from(retry_count) + 1;
    let mut spent = 0u64;
    loop {
        charges(forced, &mut attempts_left, &mut spent);
        // A forced retry interrupts this attempt instead of the whole job.
        let interruptible = forced.as_ref().map(|forced| {
            cancellation.interruptible(std::sync::Arc::clone(&forced.generation), forced.current)
        });
        let mut result = run_image_job_in_scope(
            program,
            cwd,
            std::slice::from_ref(&stage),
            timeout_ms,
            0,
            interruptible.as_ref().unwrap_or(cancellation),
        );
        spent += 1;
        if cuda_unavailable(&stage.args, &result.stderr) {
            result.output_valid = false;
            if !result.diagnostic.is_empty() {
                result.diagnostic.push_str("; ");
            }
            result.diagnostic.push_str(
                "Anime4K CUDA is unavailable: this engine was built without CUDA support",
            );
            return (result, attempts(spent));
        }
        if result.succeeded()
            || cancellation.is_cancelled()
            || result.diagnostic.contains("cleanup was not confirmed")
            || result.diagnostic.contains("cleanup unconfirmed")
            || (result.started && !result.finished)
        {
            return (result, attempts(spent));
        }
        if charges(forced, &mut attempts_left, &mut spent) {
            continue;
        }
        if spent >= attempts_left {
            return (result, attempts(spent));
        }
        // No registry lock is held while awaiting the next attempt.
        let deadline = Instant::now() + Duration::from_secs(5);
        while Instant::now() < deadline {
            if cancellation.is_cancelled() {
                result.output_valid = false;
                result.diagnostic.push_str("; image job cancelled");
                return (result, attempts(spent));
            }
            // A forced retry restarts now instead of after the delay.
            if forced.as_ref().is_some_and(|forced| forced.pending()) {
                break;
            }
            std::thread::sleep(Duration::from_millis(100));
        }
    }
}

pub(crate) fn cuda_unavailable(args: &[String], stderr: &str) -> bool {
    args.windows(2)
        .any(|pair| pair[0] == "-M" && pair[1] == "cuda")
        && stderr.contains("CUDA is not supported")
}

fn failure(diagnostic: String) -> ProcessResult {
    ProcessResult {
        started: false,
        finished: true,
        exit_code: None,
        timed_out: false,
        output_valid: false,
        stdout: String::new(),
        stderr: String::new(),
        diagnostic,
    }
}

#[cfg(test)]
mod tests {
    use super::{
        charges, cuda_unavailable, plan, ForcedRetry, GpgpuModel, Gpu, ImageRequest, Settings,
    };

    #[test]
    fn derives_the_anime4k_argument_list() {
        let request = ImageRequest {
            input_path: "/work/input.png".into(),
            output_path: "/work/scaled.png".into(),
            scale: 2,
            denoise: 2,
            settings: Settings {
                fast_mode: true,
                gpu_mode: true,
                gpgpu_model: GpgpuModel::Opencl,
                opencl_parallel_io: false,
                opencl_command_queues: 2,
                acnet: true,
                hdn_mode: true,
                preserve_alpha: true,
                passes: 2,
                push_color_count: 0,
                push_color_strength: 0.0,
                push_gradient_strength: 0.0,
                pre_processing_filters: None,
                post_processing_filters: None,
                gpu: Some(Gpu {
                    platform_id: 1,
                    device_id: 2,
                }),
            },
            timeout_ms: 120000,
            retry_count: 0,
        };
        let stage = plan(&request).expect("valid Anime4K settings");
        for pair in [
            ["-z", "2"],
            ["-f", "-q"],
            ["-M", "opencl"],
            ["-Q", "2"],
            ["-L", "2"],
            ["-w", "-H"],
            ["-h", "1"],
            ["-d", "2"],
        ] {
            assert!(stage.args.windows(2).any(|value| value == pair));
        }
        assert!(stage.args.contains(&"-A".to_owned()));
        assert!(plan(&ImageRequest {
            scale: 0,
            ..request
        })
        .is_err());
    }

    #[test]
    fn reports_only_the_upstream_cuda_unavailable_response() {
        let cuda = vec!["-M".into(), "cuda".into()];
        let opencl = vec!["-M".into(), "opencl".into()];
        assert!(cuda_unavailable(&cuda, "CUDA is not supported\n"));
        assert!(!cuda_unavailable(&opencl, "CUDA is not supported\n"));
        assert!(!cuda_unavailable(&cuda, "CUDA device unavailable"));
    }

    #[test]
    fn a_forced_retry_pays_for_the_attempts_already_spent() {
        let generation = std::sync::Arc::new(std::sync::atomic::AtomicU64::new(0));
        let mut forced = Some(ForcedRetry::new(&generation));
        let mut attempts_left = 2u64;
        let mut spent = 1u64;
        assert!(!charges(&mut forced, &mut attempts_left, &mut spent));
        generation.fetch_add(1, std::sync::atomic::Ordering::AcqRel);
        assert!(charges(&mut forced, &mut attempts_left, &mut spent));
        // The spent attempt is returned and the click grants its own attempt.
        assert_eq!(attempts_left, 2);
        assert_eq!(spent, 0);
        assert!(!forced.as_ref().expect("retry signal").pending());
    }
}
