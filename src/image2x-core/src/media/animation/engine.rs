//! Cancellable NCNN upscaling passes for owned animation frames.

use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
mod setup;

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
    pub converter: Option<crate::engines::still::converter::Settings>,
    pub converter_devices: Vec<crate::media::video::scale::VideoGpu>,
    pub anime: Option<crate::engines::still::anime4k::image::Settings>,
    pub caffe: Option<CaffeSettings>,
}

#[derive(Clone, Debug, serde::Deserialize, serde::Serialize)]
pub struct CaffeSettings {
    pub process: String,
    pub gpu: u32,
    pub batch: u32,
    pub crop: u32,
    #[serde(default)]
    pub devices: Vec<CaffeDevice>,
}

#[derive(Clone, Debug, serde::Deserialize, serde::Serialize)]
pub struct CaffeDevice {
    pub gpu: u32,
    pub batch: u32,
    pub crop: u32,
}

pub(crate) fn parallel_limit(threads: Option<&str>, devices: usize) -> Result<usize, String> {
    let count = match threads {
        Some(threads) => threads
            .split(':')
            .next()
            .ok_or("missing thread count")?
            .parse::<usize>()
            .map_err(|_| "invalid thread count")?,
        None => 0,
    };
    Ok(if count == 0 {
        devices
    } else {
        count.min(devices)
    })
}

static CAFFE_CURSOR: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);

pub(crate) fn caffe_device(settings: &CaffeSettings) -> Result<CaffeDevice, String> {
    if !matches!(settings.process.as_str(), "cpu" | "gpu" | "cudnn")
        || (settings.process == "cpu" && !settings.devices.is_empty())
    {
        return Err("invalid Caffe processor or multi-GPU selection".into());
    }
    let device = if settings.devices.is_empty() {
        CaffeDevice {
            gpu: settings.gpu,
            batch: settings.batch,
            crop: settings.crop,
        }
    } else {
        let index = CAFFE_CURSOR.fetch_add(1, std::sync::atomic::Ordering::Relaxed)
            % settings.devices.len();
        settings.devices[index].clone()
    };
    if device.batch == 0
        || device.batch > i32::MAX as u32
        || device.crop == 0
        || device.crop > i32::MAX as u32
        || device.gpu > i32::MAX as u32
    {
        return Err("invalid Caffe GPU batch or crop size".into());
    }
    Ok(device)
}

pub(crate) struct EngineResult {
    pub frames: PathBuf,
    pub scale: u32,
}

/// Pass progress callback; observed paths belong to the caller's workspace.
pub(crate) type Progress<'a> =
    dyn FnMut(usize, usize, u64, &Path, &Path, bool) -> Result<(), String> + 'a;

enum Retry {
    Srmd(crate::engines::still::srmd::retry::Lease),
    Other(crate::engines::still::retry::Lease),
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
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "animation path is not UTF-8".into())
}

fn frame_names(input: &Path, count: usize) -> Result<Vec<std::ffi::OsString>, String> {
    let mut names = Vec::new();
    for entry in fs::read_dir(input).map_err(|e| format!("animation frames: {e}"))? {
        let entry = entry.map_err(|e| format!("animation frames: {e}"))?;
        if !entry.file_type().map_err(|e| e.to_string())?.is_file()
            || entry
                .path()
                .extension()
                .and_then(|s| s.to_str())
                .map(|s| s.to_ascii_lowercase())
                .as_deref()
                != Some("png")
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
    let reader = decoder
        .read_info()
        .map_err(|e| format!("invalid animation PNG: {e}"))?;
    Ok((reader.info().width, reader.info().height))
}

fn wait_real_video_retry(deadline: Instant, cancellation: &Cancellation) -> Result<(), String> {
    let until = Instant::now()
        .checked_add(std::time::Duration::from_secs(5))
        .ok_or("video retry delay is too large")?;
    loop {
        if cancellation.is_cancelled() {
            return Err("video retry cancelled".into());
        }
        let now = Instant::now();
        if now >= deadline {
            return Err("video retry deadline exceeded".into());
        }
        if now >= until {
            return Ok(());
        }
        // The retry registry lock is not held while waiting, so Stop can
        // interrupt the pause without waiting for the full delay.
        std::thread::sleep(
            until
                .min(deadline)
                .saturating_duration_since(now)
                .min(std::time::Duration::from_millis(100)),
        );
    }
}

fn validate_frames(
    folder: &Path,
    input: &Path,
    names: &[std::ffi::OsString],
    scale: u32,
) -> Result<(), String> {
    if frame_names(folder, names.len())? != names {
        return Err("scaled animation frame names do not match input".into());
    }
    for name in names {
        let mut file =
            fs::File::open(folder.join(name)).map_err(|e| format!("scaled frame: {e}"))?;
        let mut signature = [0; 8];
        file.read_exact(&mut signature)
            .map_err(|e| format!("scaled frame: {e}"))?;
        if signature != *b"\x89PNG\r\n\x1a\n" {
            return Err("scaled animation frame is not PNG".into());
        }
        let (width, height) = dimensions(&input.join(name))?;
        let expected = (
            width.checked_mul(scale).ok_or("animation width overflow")?,
            height
                .checked_mul(scale)
                .ok_or("animation height overflow")?,
        );
        if dimensions(&folder.join(name))? != expected {
            return Err("scaled animation frame dimensions do not match the engine pass".into());
        }
    }
    Ok(())
}

/// The callback may watch the output and restore opacity before the next pass.
/// Paths are owned by the caller's workspace and must not outlive that workspace.
pub(crate) fn run_with_progress(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: &mut Progress<'_>,
) -> Result<EngineResult, String> {
    if matches!(request.engine.as_str(), "waifu2x-converter" | "anime4k")
        && !request.converter_devices.is_empty()
    {
        return crate::media::animation::parallel::run(
            application,
            request,
            deadline,
            cancellation,
            progress,
        );
    }
    run_with_retry_policy(
        application,
        request,
        deadline,
        cancellation,
        select_device,
        progress,
        false,
    )
}

/// Video jobs retain the selected retry count; the deadline still bounds execution.
pub(crate) fn run_video(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: &mut Progress<'_>,
) -> Result<EngineResult, String> {
    if !matches!(
        request.engine.as_str(),
        "waifu2x-ncnn-vulkan"
            | "srmd-ncnn-vulkan"
            | "srmd-cuda"
            | "waifu2x-caffe"
            | "realsr-ncnn-vulkan"
            | "realesrgan-ncnn-vulkan"
            | "realcugan-ncnn-vulkan"
            | "waifu2x-converter"
            | "anime4k"
    ) {
        return Err("unsupported video engine".into());
    }
    run_with_retry_policy(
        application,
        request,
        deadline,
        cancellation,
        select_device,
        progress,
        true,
    )
}

pub(crate) fn run_with_retry_policy(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: &mut Progress<'_>,
    video: bool,
) -> Result<EngineResult, String> {
    let setup::Setup {
        engine,
        root,
        input,
        names,
        runtime,
        executable,
        model_path,
        extra_model,
        actual,
        base,
    } = setup::prepare(application, request, video)?;
    let retry = if matches!(engine, "srmd-ncnn-vulkan" | "srmd-cuda") {
        Retry::Srmd(if video {
            crate::engines::still::srmd::retry::Lease::register_video(&request.id)?
        } else {
            crate::engines::still::srmd::retry::Lease::register(&request.id)?
        })
    } else {
        Retry::Other(if video {
            crate::engines::still::retry::Lease::register_video(&request.id, engine)?
        } else {
            crate::engines::still::retry::Lease::register_for(&request.id, engine)?
        })
    };
    let mut generation = retry
        .generation()
        .load(std::sync::atomic::Ordering::Acquire);
    let mut source = input;
    let mut pass = 0usize;
    let mut passes = 0usize;
    let mut planned = 1u32;
    if matches!(engine, "waifu2x-converter" | "anime4k") {
        planned = actual;
        passes = 1;
    } else {
        while planned < actual {
            planned = planned
                .checked_mul(base)
                .ok_or("animation scale overflow")?;
            passes += 1;
        }
    }
    if planned != actual {
        return Err("invalid animation pass plan".into());
    }
    while pass < passes {
        if cancellation.is_cancelled() || Instant::now() >= deadline {
            return Err("animation processing cancelled or timed out".into());
        }
        let device = select_device(pass)?;
        if device
            .tile
            .as_ref()
            .is_some_and(|tiles| !tiles.split(',').all(|t| t.parse::<u32>().is_ok()))
            || device.gpu.as_ref().is_some_and(|g| {
                g.is_empty()
                    || !g
                        .split(',')
                        .all(|id| id.parse::<i32>().is_ok_and(|n| n >= -1))
            })
        {
            return Err("invalid animation GPU selection".into());
        }
        let output = root.join(format!("engine-pass-{pass}"));
        let mut attempts =
            u64::from(request.retry_count) + u64::from(request.force_retry_count) + 1;
        let mut attempt = 0u64;
        loop {
            fs::create_dir(&output).map_err(|e| format!("reserve animation output: {e}"))?;
            attempt += 1;
            progress(pass, passes, attempt, &source, &output, false)?;
            let args = if engine == "anime4k" {
                let mut settings = request.anime.clone().ok_or("missing Anime4K settings")?;
                if let Some(platform) = &device.gpu {
                    let platform_id = platform.parse().map_err(|_| "invalid Anime4K platform")?;
                    let device_id = device
                        .tile
                        .as_ref()
                        .ok_or("missing Anime4K device")?
                        .parse()
                        .map_err(|_| "invalid Anime4K device")?;
                    settings.gpu = Some(crate::engines::still::anime4k::image::Gpu {
                        platform_id,
                        device_id,
                    });
                }
                crate::engines::still::anime4k::image::plan(
                    &crate::engines::still::anime4k::image::ImageRequest {
                        input_path: text(&source)?,
                        output_path: text(&output)?,
                        scale: base,
                        denoise: request.denoise,
                        settings,
                        timeout_ms: 1,
                        retry_count: 0,
                    },
                )?
                .args
            } else if engine == "waifu2x-converter" {
                let mut settings = request
                    .converter
                    .clone()
                    .ok_or("missing Converter settings")?;
                if let Some(gpu) = &device.gpu {
                    settings.processor =
                        Some(gpu.parse().map_err(|_| "invalid Converter processor")?);
                }
                if let Some(tile) = &device.tile {
                    settings.block_size =
                        tile.parse().map_err(|_| "invalid Converter block size")?;
                }
                let mut args = crate::engines::still::converter::plan(
                    &text(&source)?,
                    &text(&output)?,
                    base,
                    request.denoise,
                    &runtime,
                    &settings,
                )?
                .args;
                args.extend(["-a".into(), "0".into(), "-r".into(), "0".into()]);
                if let Some(threads) = &request.threads {
                    let count = threads
                        .split(':')
                        .next()
                        .ok_or("missing Converter thread count")?
                        .parse::<u32>()
                        .map_err(|_| "invalid Converter thread count")?;
                    if count > i32::MAX as u32 {
                        return Err("invalid Converter thread count".into());
                    }
                    args.extend(["-j".into(), count.to_string()]);
                }
                args
            } else {
                let mut args = vec![
                    "-i".into(),
                    text(&source)?,
                    "-o".into(),
                    text(&output)?,
                    "-s".into(),
                    base.to_string(),
                ];
                if matches!(
                    engine,
                    "waifu2x-ncnn-vulkan" | "srmd-ncnn-vulkan" | "realcugan-ncnn-vulkan"
                ) {
                    args.extend([
                        "-n".into(),
                        if pass == 0 { request.denoise } else { -1 }.to_string(),
                    ]);
                }
                if request.tta {
                    args.push("-x".into());
                }
                if let Some(gpu) = &device.gpu {
                    args.extend(["-g".into(), gpu.clone()]);
                }
                if let Some(tile) = &device.tile {
                    args.extend(["-t".into(), tile.clone()]);
                }
                if let Some(threads) = &request.threads {
                    args.extend(["-j".into(), threads.clone()]);
                }
                args.extend(["-m".into(), text(&model_path)?]);
                if let Some(name) = extra_model {
                    args.extend(["-n".into(), name.into()]);
                }
                args
            };
            let child = cancellation.interruptible(retry.generation().clone(), generation);
            // The process runner drains pipes and waits for the process group before
            // returning. Do not remove or reuse an output if cleanup is unconfirmed.
            // Upstream CLIs: github.com/MrZihan/Super-resolution-SR-CUDA/blob/main/Linux/main.cu
            // and github.com/Gin-no-kami/waifu2x-caffe/blob/v1.1.2/waifu2x-caffe/Source.cpp.
            let process = if matches!(engine, "srmd-cuda" | "waifu2x-caffe") {
                if device.gpu.is_some() || device.tile.as_deref().is_some_and(|tile| tile != "0") {
                    return Err("unsupported animation GPU allocation".into());
                }
                let denoise = if pass == 0 { request.denoise } else { -1 };
                if engine == "waifu2x-caffe" {
                    let settings = request.caffe.as_ref().ok_or("missing Caffe settings")?;
                    let denoise = if denoise == 0 && request.model == "anime_style_art" {
                        1
                    } else {
                        denoise
                    };
                    crate::engines::still::caffe::run(crate::engines::still::caffe::RunRequest {
                        executable: &executable,
                        runtime: &runtime,
                        source: &source,
                        output: &output,
                        names: &names,
                        model: &model_path,
                        scale: base,
                        denoise,
                        tta: request.tta,
                        settings,
                        threads: request.threads.as_deref(),
                        deadline,
                        cancel: &child,
                    })?
                } else {
                    let model_file = model_path.join(format!(
                        "{}_x{base}.acc",
                        if denoise == -1 { "srnf" } else { "sr" }
                    ));
                    if !model_file.is_file() {
                        return Err(format!(
                            "SRMD CUDA model is unavailable: {}",
                            model_file.display()
                        ));
                    }
                    let staged = root.join(format!("srmd-input-{pass}-{attempt}"));
                    fs::create_dir(&staged)
                        .map_err(|error| format!("reserve SRMD input: {error}"))?;
                    let mut last =
                        crate::engines::frame::pass::process::failure("animation has no frames");
                    for name in &names {
                        if child.is_cancelled() {
                            break;
                        }
                        let input = staged.join("input.png");
                        let mut original = fs::File::open(source.join(name))
                            .map_err(|error| format!("SRMD frame: {error}"))?;
                        let mut copy = fs::OpenOptions::new()
                            .write(true)
                            .create_new(true)
                            .open(&input)
                            .map_err(|error| format!("reserve SRMD frame: {error}"))?;
                        std::io::copy(&mut original, &mut copy)
                            .map_err(|error| format!("stage SRMD frame: {error}"))?;
                        drop(copy);
                        let args = vec![
                            "-i".into(),
                            "input.png".into(),
                            "-o".into(),
                            text(&output.join(name))?,
                            "-s".into(),
                            base.to_string(),
                            "-n".into(),
                            denoise.to_string(),
                            "-m".into(),
                            text(&model_path)?,
                        ];
                        last = crate::engines::frame::pass::process::run(
                            &executable,
                            &args,
                            &staged,
                            deadline,
                            &child,
                        );
                        if last.started && !last.finished {
                            break;
                        }
                        fs::remove_file(&input)
                            .map_err(|error| format!("SRMD input cleanup: {error}"))?;
                        if !last.started
                            || !last.finished
                            || last.exit_code != Some(0)
                            || !last.diagnostic.is_empty()
                            || child.is_cancelled()
                        {
                            break;
                        }
                    }
                    if !last.started || last.finished {
                        fs::remove_dir(&staged)
                            .map_err(|error| format!("SRMD staging cleanup: {error}"))?;
                    }
                    last
                }
            } else {
                crate::engines::frame::pass::process::run(
                    &executable,
                    &args,
                    &runtime,
                    deadline,
                    &child,
                )
            };
            if process.started && !process.finished {
                return Err(format!(
                    "animation process cleanup unconfirmed; retain workspace {}: {}",
                    root.display(),
                    process.diagnostic
                ));
            }
            if engine == "anime4k"
                && crate::engines::still::anime4k::image::cuda_unavailable(&args, &process.stderr)
            {
                fs::remove_dir_all(&output)
                    .map_err(|e| format!("animation output cleanup: {e}"))?;
                return Err(
                    "Anime4K CUDA is unavailable: this engine was built without CUDA support"
                        .into(),
                );
            }
            let result = if !process.started
                || process.exit_code != Some(0)
                || !process.diagnostic.is_empty()
            {
                Err(format!(
                    "animation engine: {} {}",
                    process.diagnostic, process.stderr
                ))
            } else if child.is_cancelled() {
                Err("animation pass interrupted".into())
            } else {
                validate_frames(&output, &source, &names, base)
            };
            let mut next = retry
                .generation()
                .load(std::sync::atomic::Ordering::Acquire);
            if result.is_ok() && next == generation {
                progress(pass, passes, attempt, &source, &output, true)?;
                if cancellation.is_cancelled() {
                    return Err("animation processing cancelled".into());
                }
                validate_frames(&output, &source, &names, base)?;
                next = retry
                    .generation()
                    .load(std::sync::atomic::Ordering::Acquire);
                if next == generation {
                    break;
                }
            }
            let error = result
                .err()
                .unwrap_or_else(|| "animation pass interrupted for retry".into());
            fs::remove_dir_all(&output).map_err(|e| format!("animation retry cleanup: {e}"))?;
            if cancellation.is_cancelled() || Instant::now() >= deadline {
                return Err(error);
            }
            attempts = attempts
                .saturating_sub(1)
                .saturating_add(next.saturating_sub(generation));
            generation = next;
            if attempts == 0 {
                return Err(error);
            }
            if video
                && matches!(
                    engine,
                    "realsr-ncnn-vulkan" | "realesrgan-ncnn-vulkan" | "realcugan-ncnn-vulkan"
                )
            {
                wait_real_video_retry(deadline, cancellation)
                    .map_err(|wait| format!("{error}; {wait}"))?;
            }
        }
        source = output;
        pass += 1;
    }
    Ok(EngineResult {
        frames: source,
        scale: actual,
    })
}
