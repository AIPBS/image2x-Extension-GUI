//! Real-CUGAN GIF processing built on the shared cancellable process runner.

use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use crate::frame_cancel::Cancellation;
use crate::gif_media::{command, extract};
use crate::protocol::GifRequest;
use crate::runtime::{is_executable, runtime_root};

/// Geometry to apply after scaling, using ImageMagick geometry syntax.
#[derive(Debug)]
pub(crate) enum Resize {
    Exact(u32, u32),
    Fit(u32, u32),
    Expand(u32, u32),
}

/// Settings supplied by the presentation layer for one GIF.
#[derive(Debug)]
pub(crate) struct GifJob {
    pub(crate) input: PathBuf,
    pub(crate) output: PathBuf,
    pub(crate) scale: u32,
    pub(crate) always_use_2x: bool,
    pub(crate) denoise: i32,
    pub(crate) model: String,
    /// Engine switches: -g, -t, -j and -x.
    pub(crate) options: Vec<String>,
    pub(crate) resize: Option<Resize>,
    pub(crate) optimize: bool,
    pub(crate) retries: u32,
}

/// Register cancellation, validate the wire settings and run a complete job.
pub(crate) fn run_request(
    application: &Path,
    id: &str,
    request: &GifRequest,
) -> Result<String, String> {
    if request.timeout_ms == 0 {
        return Err("GIF timeout must be positive".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(request.timeout_ms))
        .ok_or("GIF timeout is too large")?;
    let resize = match request.resize_mode.as_str() {
        "none" => None,
        "exact" if request.width > 0 && request.height > 0 => {
            Some(Resize::Exact(request.width, request.height))
        }
        "fit" if request.width > 0 && request.height > 0 => {
            Some(Resize::Fit(request.width, request.height))
        }
        "expand" if request.width > 0 && request.height > 0 => {
            Some(Resize::Expand(request.width, request.height))
        }
        _ => return Err("invalid GIF resize settings".into()),
    };
    let job = GifJob {
        input: PathBuf::from(&request.input_path),
        output: PathBuf::from(&request.output_path),
        scale: request.scale,
        always_use_2x: request.always_use_2x,
        denoise: request.denoise,
        model: request.model.clone(),
        options: request.options.clone(),
        resize,
        optimize: request.optimize,
        retries: request.retry_count,
    };
    let mut cancellation = Cancellation::register(id)?;
    run(application, &job, deadline, &mut cancellation)?;
    Ok(request.output_path.clone())
}

fn scale_plan(requested: u32, always_2: bool) -> Result<(u32, u32), String> {
    if !(1..=1024).contains(&requested) {
        return Err("GIF scale must be between 1 and 1024".into());
    }
    if always_2 || requested <= 1 {
        return Ok((2, requested.max(2).next_power_of_two()));
    }
    if requested <= 4 {
        return Ok((requested, requested));
    }
    let mut choices = [(2, 2), (3, 3), (4, 4)];
    for (base, scale) in &mut choices {
        while *scale < requested {
            *scale *= *base;
        }
    }
    choices.sort_by_key(|(base, scale)| (*scale, std::cmp::Reverse(*base)));
    Ok(choices[0])
}

fn validate_options(options: &[String]) -> Result<(), String> {
    let mut i = 0;
    while i < options.len() {
        match options[i].as_str() {
            "-x" => i += 1,
            "-g" | "-t" | "-j" if i + 1 < options.len() => i += 2,
            _ => return Err(format!("unsupported Real-CUGAN option: {}", options[i])),
        }
    }
    Ok(())
}

fn checked_frames(folder: &Path, count: usize) -> Result<(), String> {
    let entries = fs::read_dir(folder)
        .map_err(|e| format!("scaled frames: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("scaled frames: {e}"))?;
    if entries.len() != count {
        return Err(format!(
            "expected {count} scaled frames, found {}",
            entries.len()
        ));
    }
    for n in 1..=count {
        let path = folder.join(format!("{n:08}.png"));
        let mut file = fs::File::open(&path).map_err(|e| format!("scaled frame: {e}"))?;
        let mut signature = [0; 8];
        file.read_exact(&mut signature)
            .map_err(|e| format!("scaled frame: {e}"))?;
        if signature != *b"\x89PNG\r\n\x1a\n" {
            return Err(format!("scaled frame is not PNG: {}", path.display()));
        }
    }
    Ok(())
}

fn path_string(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "path is not UTF-8".into())
}

/// Process and publish one GIF. The destination must not already exist.
///
/// Cancellation registration is owned by the caller. This function commits
/// the token before publishing, so a successful cancellation cannot race a
/// successful output publication.
pub(crate) fn run(
    application: &Path,
    job: &GifJob,
    deadline: Instant,
    cancellation: &mut Cancellation,
) -> Result<PathBuf, String> {
    validate_options(&job.options)?;
    if !matches!(
        job.model.as_str(),
        "models-se" | "models-pro" | "models-nose"
    ) || !(-1..=3).contains(&job.denoise)
        || job.retries > 100
    {
        return Err("invalid Real-CUGAN model, denoise or retry count".into());
    }
    let runtime = fs::canonicalize(runtime_root(application).join("realcugan-ncnn-vulkan"))
        .map_err(|e| format!("Real-CUGAN runtime: {e}"))?;
    let executable = runtime.join("realcugan-ncnn-vulkan");
    let model = runtime.join(&job.model);
    if !executable.is_file() || !is_executable(&executable) || !model.is_dir() {
        return Err("Real-CUGAN executable or model directory is unavailable".into());
    }
    let (base, scale) = scale_plan(job.scale, job.always_use_2x)?;
    let gif = extract(&job.input, deadline, cancellation)?;
    let mut input = gif.frames();
    let mut current = 1;
    let mut round = 0;
    while current < scale {
        round += 1;
        let output = input
            .parent()
            .ok_or("workspace has no parent")?
            .join(format!("scaled-{round}"));
        let mut last_error = String::new();
        for attempt in 0..=job.retries {
            if attempt > 0 {
                fs::remove_dir_all(&output).map_err(|e| format!("retry cleanup: {e}"))?;
            }
            fs::create_dir(&output).map_err(|e| format!("scaled frame directory: {e}"))?;
            let mut args = vec![
                "-i".into(),
                path_string(&input)?,
                "-o".into(),
                path_string(&output)?,
                "-s".into(),
                base.to_string(),
                "-n".into(),
                if round == 1 { job.denoise } else { -1 }.to_string(),
                "-m".into(),
                path_string(&model)?,
            ];
            args.extend(job.options.iter().cloned());
            let attempt_result = command(&executable, &args, &runtime, deadline, cancellation)
                .and_then(|_| checked_frames(&output, gif.metadata.delays.len()));
            match attempt_result {
                Ok(()) => {
                    last_error.clear();
                    break;
                }
                Err(e) => last_error = e,
            }
            if cancellation.is_cancelled() || Instant::now() >= deadline {
                break;
            }
        }
        if !last_error.is_empty() {
            return Err(last_error);
        }
        input = output;
        current *= base;
    }

    let mut args = Vec::new();
    for (index, delay) in gif.metadata.delays.iter().enumerate() {
        args.extend([
            "-delay".into(),
            delay.to_string(),
            path_string(&input.join(format!("{:08}.png", index + 1)))?,
        ]);
    }
    {
        let geometry = match &job.resize {
            Some(Resize::Exact(w, h)) => Some(format!("{w}x{h}!")),
            Some(Resize::Fit(w, h)) => Some(format!("{w}x{h}")),
            Some(Resize::Expand(w, h)) if w > h => Some(w.to_string()),
            Some(Resize::Expand(_, h)) => Some(format!("x{h}")),
            None if scale != job.scale => Some(format!(
                "{}x{}!",
                gif.metadata
                    .width
                    .checked_mul(job.scale)
                    .ok_or("GIF width overflow")?,
                gif.metadata
                    .height
                    .checked_mul(job.scale)
                    .ok_or("GIF height overflow")?
            )),
            None => None,
        };
        if let Some(geometry) = geometry {
            args.extend(["-resize".into(), geometry]);
        }
    }
    // The existing Qt GIF assembler always requests infinite looping.
    args.extend(["-loop".into(), "0".into(), "assembled.gif".into()]);
    let cwd = input.parent().ok_or("workspace has no parent")?;
    command(Path::new("convert"), &args, cwd, deadline, cancellation)?;
    let mut assembled = cwd.join("assembled.gif");
    if job.optimize {
        command(
            Path::new("gifsicle"),
            &[
                "-O3".into(),
                "-i".into(),
                "assembled.gif".into(),
                "-o".into(),
                "optimized.gif".into(),
            ],
            cwd,
            deadline,
            cancellation,
        )?;
        let optimized = cwd.join("optimized.gif");
        if fs::metadata(&optimized)
            .map_err(|e| format!("optimized GIF: {e}"))?
            .len()
            < fs::metadata(&assembled)
                .map_err(|e| format!("assembled GIF: {e}"))?
                .len()
        {
            assembled = optimized;
        }
    }
    let mut source = fs::File::open(&assembled).map_err(|e| format!("assembled GIF: {e}"))?;
    let mut header = [0; 6];
    source
        .read_exact(&mut header)
        .map_err(|e| format!("assembled GIF: {e}"))?;
    if &header != b"GIF87a" && &header != b"GIF89a" {
        return Err("invalid assembled GIF".into());
    }
    drop(source);
    let parent = job
        .output
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let parent = fs::canonicalize(parent).map_err(|e| format!("output directory: {e}"))?;
    let name = job.output.file_name().ok_or("output filename is missing")?;
    let destination = parent.join(name);
    // The temporary file is created alongside the final destination, so its
    // hard link publishes atomically without overwriting an existing file.
    let mut temporary = None;
    for n in 0..128 {
        let path = parent.join(format!(".image2x-gif-{}-{n}.tmp", std::process::id()));
        match OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(file) => {
                temporary = Some((path, file));
                break;
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("output staging: {e}")),
        }
    }
    let (temp_path, mut staged) = temporary.ok_or("unable to reserve output staging file")?;
    let publish = (|| -> Result<(), String> {
        let mut source = fs::File::open(&assembled).map_err(|e| e.to_string())?;
        std::io::copy(&mut source, &mut staged).map_err(|e| format!("output staging: {e}"))?;
        staged.flush().map_err(|e| format!("output staging: {e}"))?;
        if cancellation.complete() {
            return Err("GIF processing cancelled".into());
        }
        fs::hard_link(&temp_path, &destination).map_err(|e| format!("output publication: {e}"))?;
        Ok(())
    })();
    drop(staged);
    let cleanup = fs::remove_file(&temp_path);
    publish?;
    cleanup.map_err(|e| format!("output staging cleanup: {e}"))?;
    Ok(destination)
}
