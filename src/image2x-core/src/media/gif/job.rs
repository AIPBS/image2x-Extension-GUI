//! Real-CUGAN GIF processing built on the shared cancellable process runner.

use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use serde_json::Value;

use crate::ipc::cancel::frames::Cancellation;
use crate::ipc::protocol::GifRequest;
use crate::media::gif::media::{command, extract};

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
    pub(crate) denoise: i32,
    pub(crate) resize: Option<Resize>,
    pub(crate) disable_resize: bool,
    pub(crate) optimize: bool,
}

/// Register cancellation, validate the wire settings and run a complete job.
pub(crate) fn run_request(
    application: &Path,
    id: &str,
    request: &GifRequest,
) -> Result<Value, String> {
    if request.timeout_ms == 0 {
        return Err("GIF timeout must be positive".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(request.timeout_ms))
        .ok_or("GIF timeout is too large")?;
    let resize = match (request.requested_scale, request.resize_mode.as_str()) {
        (Some(_), _) => None,
        (None, "none") => None,
        (None, "exact") if request.width > 0 && request.height > 0 => {
            Some(Resize::Exact(request.width, request.height))
        }
        (None, "fit") if request.width > 0 && request.height > 0 => {
            Some(Resize::Fit(request.width, request.height))
        }
        (None, "expand") if request.width > 0 && request.height > 0 => {
            Some(Resize::Expand(request.width, request.height))
        }
        _ => return Err("invalid GIF resize settings".into()),
    };
    let mut job = GifJob {
        input: PathBuf::from(&request.input_path),
        output: PathBuf::from(&request.output_path),
        scale: request.scale,
        denoise: request.denoise,
        resize,
        disable_resize: request.disable_resize,
        optimize: request.optimize,
    };
    let cancellation = Cancellation::register(id)?;
    let gpu_lease = if request.uses_gpu_exchange() {
        Some(match &request.gpu_devices {
            Some(devices) => crate::engines::still::srmd::gpu::Lease::selected(
                id, &request.engine, devices.clone(),
            ),
            None => crate::engines::still::srmd::gpu::Lease::register(id)?,
        })
    } else {
        None
    };
    run(
        application,
        &mut job,
        request,
        id,
        deadline,
        &cancellation,
        gpu_lease.as_ref(),
    )
}

fn path_string(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "path is not UTF-8".into())
}

/// Process and publish one GIF. The destination must not already exist.
///
/// The cancellation token stays owned until disposition finishes. Its commit
/// closes cancellation atomically with publication; subsequent destructive
/// disposition cannot race an accepted cancellation.
pub(crate) fn run(
    application: &Path,
    job: &mut GifJob,
    request: &GifRequest,
    id: &str,
    deadline: Instant,
    cancellation: &Cancellation,
    gpu_lease: Option<&crate::engines::still::srmd::gpu::Lease>,
) -> Result<Value, String> {
    if request.engine == "realcugan-ncnn-vulkan" && !(-1..=3).contains(&job.denoise) {
        return Err("invalid Real-CUGAN denoise level".into());
    }
    let mut gif = extract(&job.input, deadline, cancellation)?;
    let result = (|| -> Result<Value, String> {
        if request.requested_scale.is_some() {
            let (scale, resize, output) = crate::media::gif::policy::plan(request, &gif.metadata)?;
            job.scale = scale;
            job.resize = resize;
            job.output = output;
        }
        let (input, scale) = crate::media::gif::engine::scale(
            application,
            id,
            request,
            crate::media::gif::engine::Frames {
                path: gif.frames(),
                count: gif.metadata.delays.len(),
                scale: job.scale,
            },
            deadline,
            cancellation,
            gpu_lease,
        )?;

        let mut args = Vec::new();
        for (index, delay) in gif.metadata.delays.iter().enumerate() {
            args.extend([
                "-dispose".into(),
                "background".into(),
                "-delay".into(),
                delay.to_string(),
                path_string(&input.join(format!("{:08}.png", index + 1)))?,
            ]);
        }
        if !job.disable_resize {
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
            let directory = parent.join(format!(".image2x-gif-{}-{n}.tmp", std::process::id()));
            let mut builder = fs::DirBuilder::new();
            builder.mode(0o700);
            match builder.create(&directory) {
                Ok(()) => {
                    temporary = Some(directory);
                    break;
                }
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(e) => return Err(format!("output staging: {e}")),
            }
        }
        let directory = temporary.ok_or("unable to reserve output staging directory")?;
        let temp_path = directory.join("output");
        let publish = (|| -> Result<(), String> {
            let mut staged = OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&temp_path)
                .map_err(|e| format!("output staging: {e}"))?;
            let mut source = fs::File::open(&assembled).map_err(|e| e.to_string())?;
            std::io::copy(&mut source, &mut staged).map_err(|e| format!("output staging: {e}"))?;
            staged.flush().map_err(|e| format!("output staging: {e}"))?;
            // The registry lock covers only this no-clobber link, not disposition
            // or any external process. A later cancellation is rejected.
            cancellation.commit(|| {
                fs::hard_link(&temp_path, &destination)
                    .map_err(|e| format!("output publication: {e}"))
            })
        })();
        let cleanup = (|| -> Result<(), String> {
            match fs::remove_file(&temp_path) {
                Ok(()) => {}
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
                Err(e) => {
                    return Err(format!(
                        "output staging retained at {}: {e}",
                        directory.display()
                    ))
                }
            }
            fs::remove_dir(&directory)
                .map_err(|e| format!("output staging retained at {}: {e}", directory.display()))
        })();
        match (publish, cleanup) {
            (Err(error), Err(cleanup)) => return Err(format!("{error}; {cleanup}")),
            (Err(error), _) => return Err(error),
            (Ok(()), Err(error)) => {
                return Err(format!(
                    "{error}; GIF published at {}",
                    destination.display()
                ))
            }
            (Ok(()), Ok(())) => {}
        }
        if request.requested_scale.is_none() && request.finish.is_none() {
            return Ok(serde_json::json!({"output_path": request.output_path}));
        }
        let policy = request
            .finish
            .as_ref()
            .or_else(|| request.requested_scale.map(|_| &request.disposition));
        crate::media::gif::policy::finish(id, &job.input, &destination, policy)
            .map_err(|error| format!("{error}; published GIF was at {}", destination.display()))
    })();
    result.map_err(|error| gif.retain_if_unconfirmed(error))
}
