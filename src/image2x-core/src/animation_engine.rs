//! Cancellable NCNN upscaling passes for owned animation frames.

use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::Instant;

use crate::frame_cancel::Cancellation;
use crate::runtime::{is_executable, runtime_root};

pub(crate) struct Device {
    pub gpu: Option<String>,
    pub tile: Option<String>,
}

pub(crate) struct EngineRequest {
    pub id: String,
    pub engine: String,
    pub input: PathBuf,
    pub workspace: PathBuf,
    pub expected_frames: usize,
    pub scale: u32,
    pub denoise: i32,
    pub model: String,
    pub tta: bool,
    pub always_use_2x: bool,
    pub threads: Option<String>,
    pub retry_count: u32,
    pub force_retry_count: u32,
}

pub(crate) struct EngineResult {
    pub frames: PathBuf,
    pub scale: u32,
}

enum Retry {
    Srmd(crate::srmd_retry::Lease),
    Other(crate::waifu2x_retry::Lease),
}

impl Retry {
    fn generation(&self) -> &std::sync::Arc<std::sync::atomic::AtomicU64> {
        match self {
            Self::Srmd(lease) => &lease.generation,
            Self::Other(lease) => &lease.generation,
        }
    }
}

fn text(path: &Path) -> Result<String, String> {
    path.to_str().map(str::to_owned).ok_or_else(|| "animation path is not UTF-8".into())
}

fn frame_names(input: &Path, count: usize) -> Result<Vec<std::ffi::OsString>, String> {
    let mut names = Vec::new();
    for entry in fs::read_dir(input).map_err(|e| format!("animation frames: {e}"))? {
        let entry = entry.map_err(|e| format!("animation frames: {e}"))?;
        if !entry.file_type().map_err(|e| e.to_string())?.is_file()
            || entry.path().extension().and_then(|s| s.to_str()).map(|s| s.to_ascii_lowercase()).as_deref() != Some("png")
        {
            return Err("animation frame directory contains a non-PNG file".into());
        }
        names.push(entry.file_name());
    }
    names.sort();
    if count == 0 || names.len() != count {
        return Err("animation frame count does not match metadata".into());
    }
    Ok(names)
}

fn dimensions(path: &Path) -> Result<(u32, u32), String> {
    let file = fs::File::open(path).map_err(|e| format!("animation frame: {e}"))?;
    let decoder = png::Decoder::new(std::io::BufReader::new(file));
    let reader = decoder.read_info().map_err(|e| format!("invalid animation PNG: {e}"))?;
    Ok((reader.info().width, reader.info().height))
}

fn wait_real_video_retry(deadline: Instant, cancellation: &Cancellation) -> Result<(), String> {
    let until = Instant::now().checked_add(std::time::Duration::from_secs(5))
        .ok_or("video retry delay is too large")?;
    loop {
        if cancellation.is_cancelled() { return Err("video retry cancelled".into()); }
        let now = Instant::now();
        if now >= deadline { return Err("video retry deadline exceeded".into()); }
        if now >= until { return Ok(()); }
        // The retry registry lock is not held while waiting, so Stop can
        // interrupt the pause without waiting for the full delay.
        std::thread::sleep(until.min(deadline).saturating_duration_since(now)
            .min(std::time::Duration::from_millis(100)));
    }
}

fn validate_frames(folder: &Path, input: &Path, names: &[std::ffi::OsString], scale: u32) -> Result<(), String> {
    if frame_names(folder, names.len())? != names {
        return Err("scaled animation frame names do not match input".into());
    }
    for name in names {
        let mut file = fs::File::open(folder.join(name)).map_err(|e| format!("scaled frame: {e}"))?;
        let mut signature = [0; 8];
        file.read_exact(&mut signature).map_err(|e| format!("scaled frame: {e}"))?;
        if signature != *b"\x89PNG\r\n\x1a\n" {
            return Err("scaled animation frame is not PNG".into());
        }
        let (width, height) = dimensions(&input.join(name))?;
        let expected = (width.checked_mul(scale).ok_or("animation width overflow")?,
            height.checked_mul(scale).ok_or("animation height overflow")?);
        if dimensions(&folder.join(name))? != expected {
            return Err("scaled animation frame dimensions do not match the engine pass".into());
        }
    }
    Ok(())
}

/// Runs only in the caller's private workspace; children are reaped before return.
pub(crate) fn run(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
) -> Result<EngineResult, String> {
    run_with_progress(application, request, deadline, cancellation, select_device,
        &mut |_, _, _, _, _, _| Ok(()))
}

/// The callback may watch the output and restore opacity before the next pass.
/// Paths are owned by the caller's workspace and must not outlive that workspace.
pub(crate) fn run_with_progress(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: &mut dyn FnMut(usize, usize, u64, &Path, &Path, bool) -> Result<(), String>,
) -> Result<EngineResult, String> {
    run_with_retry_policy(application, request, deadline, cancellation, select_device, progress, false)
}

/// Video jobs retain the selected retry count; the deadline still bounds execution.
pub(crate) fn run_video(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: &mut dyn FnMut(usize, usize, u64, &Path, &Path, bool) -> Result<(), String>,
) -> Result<EngineResult, String> {
    if !matches!(request.engine.as_str(), "waifu2x-ncnn-vulkan" | "srmd-ncnn-vulkan"
        | "realsr-ncnn-vulkan" | "realesrgan-ncnn-vulkan" | "realcugan-ncnn-vulkan") {
        return Err("unsupported video engine".into());
    }
    run_with_retry_policy(application, request, deadline, cancellation, select_device, progress, true)
}

fn run_with_retry_policy(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: &mut dyn FnMut(usize, usize, u64, &Path, &Path, bool) -> Result<(), String>,
    video: bool,
) -> Result<EngineResult, String> {
    let engine: &'static str = match request.engine.as_str() {
        "waifu2x-ncnn-vulkan" => "waifu2x-ncnn-vulkan",
        "srmd-ncnn-vulkan" => "srmd-ncnn-vulkan",
        "realsr-ncnn-vulkan" => "realsr-ncnn-vulkan",
        "realesrgan-ncnn-vulkan" => "realesrgan-ncnn-vulkan",
        "realcugan-ncnn-vulkan" => "realcugan-ncnn-vulkan",
        _ => return Err("unsupported animation engine".into()),
    };
    if request.scale == 0 || request.scale > 1024 || (!video && request.retry_count > 100)
        || request.force_retry_count > 100 || request.threads.as_ref().is_some_and(|threads|
            threads.is_empty() || !threads.bytes().all(|b| b.is_ascii_digit() || b == b':' || b == b','))
    {
        return Err("invalid animation engine settings".into());
    }
    let root = fs::canonicalize(&request.workspace).map_err(|e| format!("animation workspace: {e}"))?;
    let input = fs::canonicalize(&request.input).map_err(|e| format!("animation input: {e}"))?;
    if !input.starts_with(&root) || input == root {
        return Err("animation input must be inside its workspace".into());
    }
    let names = frame_names(&input, request.expected_frames)?;
    let runtime = fs::canonicalize(runtime_root(application).join(engine))
        .map_err(|e| format!("animation runtime: {e}"))?;
    let executable = runtime.join(engine);
    if !executable.is_file() || !is_executable(&executable) {
        return Err("animation engine executable is unavailable".into());
    }
    let (model, extra_model) = match engine {
        "waifu2x-ncnn-vulkan" => (match request.model.as_str() {
            "waifu2x-cunet" => "models-cunet",
            "waifu2x-upconv-anime" => "models-upconv_7_anime_style_art_rgb",
            "waifu2x-upconv-photo" => "models-upconv_7_photo",
            _ => return Err("invalid waifu2x animation model".into()),
        }, None),
        "srmd-ncnn-vulkan" if request.model == "srmd" => ("models-srmd", None),
        "realsr-ncnn-vulkan" => (match request.model.as_str() {
            "realsr-df2k" => "models-DF2K",
            "realsr-df2k-jpeg" => "models-DF2K_JPEG",
            _ => return Err("invalid Real-SR animation model".into()),
        }, None),
        "realcugan-ncnn-vulkan" if matches!(request.model.as_str(), "models-se" | "models-pro" | "models-nose") =>
            (request.model.as_str(), None),
        "realesrgan-ncnn-vulkan" if matches!(request.model.as_str(),
            "realesr-animevideov3-x2" | "realesr-animevideov3-x3" | "realesr-animevideov3-x4"
            | "realesrgan-x4plus-anime" | "RealESRGANv2-animevideo-xsx2"
            | "RealESRGANv2-animevideo-xsx4" | "realesrgan-x4plus"
            | "realesr-general-x4v3" | "realesr-general-wdn-x4v3") =>
            ("models", Some(request.model.as_str())),
        "realesrgan-ncnn-vulkan" if crate::manifest::PROPRIETARY_MODELS.contains(&request.model.as_str()) =>
            ("models", Some(request.model.as_str())),
        _ => return Err("invalid animation model".into()),
    };
    let model_directory = if engine == "realesrgan-ncnn-vulkan"
        && crate::manifest::PROPRIETARY_MODELS.contains(&request.model.as_str())
    {
        crate::manifest::proprietary_model_roots(application).into_iter()
            .map(|root| root.join("realesrgan-ncnn-vulkan").join("models"))
            .find(|path| crate::runtime::model_available(path, &request.model, true))
            .ok_or("Real-ESRGAN animation model is unavailable")?
    } else {
        runtime.join(model)
    };
    let model_path = fs::canonicalize(model_directory).map_err(|e| format!("animation model: {e}"))?;
    if !model_path.is_dir()
        || (engine != "realesrgan-ncnn-vulkan"
            || !crate::manifest::PROPRIETARY_MODELS.contains(&request.model.as_str()))
            && !model_path.starts_with(&runtime)
    {
        return Err("animation model is outside its runtime".into());
    }
    if let Some(name) = extra_model {
        if !crate::runtime::model_available(&model_path, name, true) {
            return Err("Real-ESRGAN animation model is unavailable".into());
        }
    }
    let scale = i32::try_from(request.scale).map_err(|_| "invalid animation scale")?;
    let (actual, base) = if engine == "waifu2x-ncnn-vulkan" {
        let plan = crate::waifu2x_plan::plan(&crate::waifu2x_plan::Waifu2xPlanRequest {
            input_path: "input".into(), directory: "work".into(), base_name: "frame".into(),
            extension: "png".into(), scale: request.scale, denoise: request.denoise,
        })?;
        (plan.scale, 2)
    } else if engine == "realsr-ncnn-vulkan" {
        let plan = crate::realsr_plan::plan(&crate::realsr_plan::RealsrPlanRequest {
            input_path: "input".into(), directory: "work".into(), base_name: "frame".into(),
            extension: "png".into(), scale, settings: None,
        })?;
        (plan.scale as u32, 4)
    } else if engine == "srmd-ncnn-vulkan" {
        let plan = crate::srmd_plan::plan(&crate::srmd_plan::SrmdPlanRequest {
            input_path: "input".into(), directory: "work".into(), base_name: "frame".into(),
            extension: "png".into(), scale, denoise: request.denoise,
            model_path: text(&model_path)?, tta: request.tta,
            devices: vec![crate::srmd_plan::SrmdDevice { gpu: None, tile: 0 }],
        })?;
        (plan.scale as u32, plan.initial_scale as u32)
    } else if engine == "realesrgan-ncnn-vulkan" {
        let plan = crate::realesrgan_plan::plan(&crate::realesrgan_plan::RealEsrganPlanRequest {
            input_path: "input".into(), directory: "work".into(), base_name: "frame".into(),
            extension: "png".into(), scale, denoise: request.denoise, anime: false,
            model_index: 0, tta: request.tta, gpu_on_demand: true, gpu: None,
            tile: 0, gpus: Vec::new(), gpu_cursor: 0,
        })?;
        let stage = plan.stages.first().ok_or("Real-ESRGAN plan has no passes")?;
        let base = stage.args.windows(2).find(|pair| pair[0] == "-s")
            .ok_or("Real-ESRGAN plan has no scale")?[1].parse::<u32>()
            .map_err(|_| "invalid Real-ESRGAN pass scale")?;
        (plan.scale, base)
    } else {
        let plan = crate::realcugan_plan::plan(&crate::realcugan_plan::RealcuganPlanRequest {
            input_path: "input".into(), directory: "work".into(), base_name: "frame".into(),
            extension: "png".into(), scale, denoise: request.denoise,
            always_use_2x: request.always_use_2x && engine == "realcugan-ncnn-vulkan", settings: None,
        })?;
        (plan.scale as u32, plan.initial_scale as u32)
    };
    let retry = if engine == "srmd-ncnn-vulkan" {
        Retry::Srmd(if video { crate::srmd_retry::Lease::register_video(&request.id)? }
            else { crate::srmd_retry::Lease::register(&request.id)? })
    } else {
        Retry::Other(if video { crate::waifu2x_retry::Lease::register_video(&request.id, engine)? }
            else { crate::waifu2x_retry::Lease::register_for(&request.id, engine)? })
    };
    let mut generation = retry.generation().load(std::sync::atomic::Ordering::Acquire);
    let mut current = 1u32;
    let mut source = input;
    let mut pass = 0usize;
    let mut passes = 0usize;
    let mut planned = 1u32;
    while planned < actual {
        planned = planned.checked_mul(base).ok_or("animation scale overflow")?;
        passes += 1;
    }
    if planned != actual { return Err("invalid animation pass plan".into()); }
    while current < actual {
        if cancellation.is_cancelled() || Instant::now() >= deadline {
            return Err("animation processing cancelled or timed out".into());
        }
        let device = select_device(pass)?;
        if device.tile.as_ref().is_some_and(|tiles| !tiles.split(',').all(|t| t.parse::<u32>().is_ok()))
            || device.gpu.as_ref().is_some_and(|g| {
            g.is_empty() || !g.split(',').all(|id| id.parse::<i32>().is_ok_and(|n| n >= -1))
        }) {
            return Err("invalid animation GPU selection".into());
        }
        let output = root.join(format!("engine-pass-{pass}"));
        let mut attempts = u64::from(request.retry_count) + u64::from(request.force_retry_count) + 1;
        let mut attempt = 0u64;
        loop {
            fs::create_dir(&output).map_err(|e| format!("reserve animation output: {e}"))?;
            attempt += 1;
            progress(pass, passes, attempt, &source, &output, false)?;
            let mut args = vec!["-i".into(), text(&source)?, "-o".into(), text(&output)?,
                "-s".into(), base.to_string()];
            if matches!(engine, "waifu2x-ncnn-vulkan" | "srmd-ncnn-vulkan" | "realcugan-ncnn-vulkan") {
                args.extend(["-n".into(), if pass == 0 { request.denoise } else { -1 }.to_string()]);
            }
            if request.tta { args.push("-x".into()); }
            if let Some(gpu) = &device.gpu { args.extend(["-g".into(), gpu.clone()]); }
            if let Some(tile) = &device.tile { args.extend(["-t".into(), tile.clone()]); }
            if let Some(threads) = &request.threads { args.extend(["-j".into(), threads.clone()]); }
            args.extend(["-m".into(), text(&model_path)?]);
            if let Some(name) = extra_model { args.extend(["-n".into(), name.into()]); }
            let child = cancellation.interruptible(retry.generation().clone(), generation);
            // The process runner drains pipes and waits for the process group before
            // returning. Do not remove or reuse an output if cleanup is unconfirmed.
            let process = crate::frame_process::run(&executable, &args, &runtime, deadline, &child);
            if process.started && !process.finished {
                return Err(format!("animation process cleanup unconfirmed; retain workspace {}: {}",
                    root.display(), process.diagnostic));
            }
            let result = if !process.started || process.exit_code != Some(0) || !process.diagnostic.is_empty() {
                Err(format!("animation engine: {} {}", process.diagnostic, process.stderr))
            } else if child.is_cancelled() {
                Err("animation pass interrupted".into())
            } else {
                validate_frames(&output, &source, &names, base)
            };
            let mut next = retry.generation().load(std::sync::atomic::Ordering::Acquire);
            if result.is_ok() && next == generation {
                progress(pass, passes, attempt, &source, &output, true)?;
                if cancellation.is_cancelled() {
                    return Err("animation processing cancelled".into());
                }
                validate_frames(&output, &source, &names, base)?;
                next = retry.generation().load(std::sync::atomic::Ordering::Acquire);
                if next == generation { break; }
            }
            let error = result.err().unwrap_or_else(|| "animation pass interrupted for retry".into());
            fs::remove_dir_all(&output).map_err(|e| format!("animation retry cleanup: {e}"))?;
            if cancellation.is_cancelled() || Instant::now() >= deadline { return Err(error); }
            attempts = attempts.saturating_sub(1).saturating_add(next.saturating_sub(generation));
            generation = next;
            if attempts == 0 { return Err(error); }
            if video && matches!(engine, "realsr-ncnn-vulkan" | "realesrgan-ncnn-vulkan" | "realcugan-ncnn-vulkan") {
                wait_real_video_retry(deadline, cancellation).map_err(|wait| format!("{error}; {wait}"))?;
            }
        }
        source = output;
        current = current.checked_mul(base).ok_or("animation scale overflow")?;
        pass += 1;
    }
    Ok(EngineResult { frames: source, scale: actual })
}
