//! Complete APNG job using a private, supervised workspace.

use std::cell::Cell;
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use crate::ipc::cancel::frames::Cancellation;
use crate::ipc::protocol::GifRequest;
use crate::media::animation::engine::{self, Device, EngineRequest};
use crate::media::gif::media::workspace;
use serde_json::{json, Value};

struct Workspace {
    path: PathBuf,
    retain: Cell<bool>,
}

impl Workspace {
    fn command(
        &self,
        executable: &Path,
        args: &[String],
        deadline: Instant,
        cancel: &Cancellation,
    ) -> Result<String, String> {
        let result = crate::engines::frame::pass::process::run(
            executable, args, &self.path, deadline, cancel,
        );
        if result.started && !result.finished {
            self.retain.set(true);
            return Err(format!(
                "APNG process cleanup unconfirmed; workspace retained at {}: {}",
                self.path.display(),
                result.diagnostic
            ));
        }
        if !result.started || result.exit_code != Some(0) || !result.diagnostic.is_empty() {
            return Err(format!(
                "{}: {} {}",
                executable.display(),
                result.diagnostic,
                result.stderr
            ));
        }
        if cancel.is_cancelled() {
            return Err("APNG processing cancelled".into());
        }
        Ok(result.stdout)
    }
}

fn path_string(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "APNG path is not UTF-8".into())
}

fn validate_options(options: &[String]) -> Result<(), String> {
    let mut index = 0;
    while index < options.len() {
        match options[index].as_str() {
            "-x" => index += 1,
            "-g" | "-t" | "-j" if index + 1 < options.len() => index += 2,
            _ => return Err("unsupported Real-CUGAN option".into()),
        }
    }
    Ok(())
}

fn checked_frames(folder: &Path, count: usize) -> Result<(), String> {
    let entries = fs::read_dir(folder)
        .map_err(|e| format!("APNG frames: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("APNG frames: {e}"))?;
    if entries.len() != count {
        return Err("APNG extracted frame count differs".into());
    }
    for n in 1..=count {
        let path = folder.join(format!("{n:08}.png"));
        let metadata = fs::symlink_metadata(&path).map_err(|e| format!("APNG frame: {e}"))?;
        if !metadata.file_type().is_file() || metadata.len() == 0 {
            return Err("invalid extracted APNG frame".into());
        }
        dimensions(&path)?;
    }
    Ok(())
}

impl Drop for Workspace {
    fn drop(&mut self) {
        // An unconfirmed child may still use this tree, so leave it for recovery.
        if !self.retain.get() {
            let _ = fs::remove_dir_all(&self.path);
        }
    }
}

fn dimensions(path: &Path) -> Result<(u32, u32), String> {
    let mut header = [0; 24];
    File::open(path)
        .and_then(|mut f| f.read_exact(&mut header))
        .map_err(|e| format!("APNG header: {e}"))?;
    if &header[..8] != b"\x89PNG\r\n\x1a\n" || &header[12..16] != b"IHDR" {
        return Err("invalid APNG header".into());
    }
    let width = u32::from_be_bytes([header[16], header[17], header[18], header[19]]);
    let height = u32::from_be_bytes([header[20], header[21], header[22], header[23]]);
    if width == 0 || height == 0 {
        return Err("invalid APNG dimensions".into());
    }
    Ok((width, height))
}

fn sixteen_bit(path: &Path) -> Result<bool, String> {
    let mut header = [0; 25];
    File::open(path)
        .and_then(|mut file| file.read_exact(&mut header))
        .map_err(|e| format!("APNG frame header: {e}"))?;
    Ok(header[24] == 16)
}

fn restore_alpha(
    work: &Workspace,
    source: &Path,
    output: &Path,
    count: usize,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    for n in 1..=count {
        let name = format!("{n:08}.png");
        let original = source.join(&name);
        let scaled = output.join(&name);
        let high_precision = sixteen_bit(&scaled)?;
        let restore = if high_precision {
            true
        } else {
            let alpha = work.command(
                Path::new("identify"),
                &[
                    "-format".into(),
                    "%[opaque]".into(),
                    path_string(&original)?,
                ],
                deadline,
                cancel,
            )?;
            if !alpha.trim().eq_ignore_ascii_case("true")
                && !alpha.trim().eq_ignore_ascii_case("false")
            {
                return Err("invalid APNG opacity inspection".into());
            }
            alpha.trim().eq_ignore_ascii_case("false")
        };
        if restore {
            let (w, h) = dimensions(&scaled)?;
            let restored = work.path.join(format!("alpha-{n:08}.png"));
            if high_precision {
                let mask = work.path.join(format!("mask-{n:08}.png"));
                let args = vec![
                    "-v".into(),
                    "error".into(),
                    "-nostdin".into(),
                    "-y".into(),
                    "-i".into(),
                    path_string(&original)?,
                    "-frames:v".into(),
                    "1".into(),
                    "-vf".into(),
                    format!(
                        "format=rgba64be,alphaextract,scale={w}:{h}:flags=lanczos,format=gray16be"
                    ),
                    "-c:v".into(),
                    "png".into(),
                    "-pix_fmt".into(),
                    "gray16be".into(),
                    "-update".into(),
                    "1".into(),
                    path_string(&mask)?,
                ];
                work.command(Path::new("ffmpeg"), &args, deadline, cancel)?;
                crate::media::apng::codec::restore_16bit(&scaled, &mask, &restored)?;
                fs::remove_file(mask).map_err(|e| format!("APNG opacity mask cleanup: {e}"))?;
            } else {
                let args = vec![
                    path_string(&scaled)?,
                    "(".into(),
                    path_string(&original)?,
                    "-alpha".into(),
                    "extract".into(),
                    "-resize".into(),
                    format!("{w}x{h}!"),
                    ")".into(),
                    "-alpha".into(),
                    "off".into(),
                    "-compose".into(),
                    "CopyOpacity".into(),
                    "-composite".into(),
                    format!("PNG32:{}", path_string(&restored)?),
                ];
                work.command(Path::new("convert"), &args, deadline, cancel)?;
            }
            fs::rename(restored, scaled).map_err(|e| format!("restore APNG alpha: {e}"))?;
        }
    }
    Ok(())
}

fn publish(source: &Path, destination: &Path, cancel: &Cancellation) -> Result<(), String> {
    let parent = destination
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let parent = fs::canonicalize(parent).map_err(|e| format!("output directory: {e}"))?;
    let destination = parent.join(
        destination
            .file_name()
            .ok_or("output filename is missing")?,
    );
    let mut staging = None;
    for n in 0..128 {
        let path = parent.join(format!(".image2x-apng-{}-{n}.tmp", std::process::id()));
        match OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(file) => {
                staging = Some((path, file));
                break;
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("output staging: {e}")),
        }
    }
    let (path, mut file) = staging.ok_or("unable to reserve output staging file")?;
    let result = (|| {
        let mut input = File::open(source).map_err(|e| format!("assembled APNG: {e}"))?;
        std::io::copy(&mut input, &mut file).map_err(|e| format!("output staging: {e}"))?;
        file.flush().map_err(|e| format!("output staging: {e}"))?;
        // The registry lock serializes cancellation with the atomic no-clobber link.
        cancel.commit(|| {
            fs::hard_link(&path, &destination).map_err(|e| format!("output publication: {e}"))
        })
    })();
    drop(file);
    let cleanup = fs::remove_file(&path);
    match (result, cleanup) {
        (Err(error), Err(cleanup)) => {
            return Err(format!(
                "{error}; staging retained at {}: {cleanup}",
                path.display()
            ))
        }
        (Err(error), Ok(())) => return Err(error),
        (Ok(()), Err(error)) => {
            return Err(format!(
                "APNG published at {}; staging retained at {}: {error}",
                destination.display(),
                path.display()
            ))
        }
        (Ok(()), Ok(())) => {}
    }
    Ok(())
}

pub(crate) fn run_request(application: &Path, id: &str, job: &GifRequest) -> Result<Value, String> {
    let plan = job.animation_plan.as_ref().map(crate::media::gif::plan::plan).transpose()?;
    let engine_name = plan.as_ref().map_or(job.engine.as_str(), |plan| plan.engine.as_str());
    let gpu_on_demand = plan.as_ref().map_or_else(|| job.uses_gpu_exchange(), |plan| plan.gpu_on_demand);
    let denoise = plan.as_ref().map_or(job.denoise, |plan| plan.denoise);
    let model_name = plan.as_ref().map_or(job.model.as_str(), |plan| plan.model.as_str());
    let planned_options = match (&plan, &job.realcugan_options) {
        (Some(plan), Some(options)) if plan.realcugan => {
            Some(crate::engines::still::real::realcugan::media_options(options)?.options)
        }
        (Some(plan), _) if plan.realcugan => return Err("invalid Real-CUGAN options".into()),
        _ => None,
    };
    let options = planned_options.as_deref().unwrap_or(&job.options);
    let retry_count = job.retries()?;
    if job.timeout_ms == 0 || retry_count > 100 {
        return Err("invalid APNG timeout or retry count".into());
    }
    if job.engine_settings.is_none() {
        validate_options(options)?;
    }
    if !matches!(
        engine_name,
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
        return Err("unsupported APNG engine".into());
    }
    if engine_name == "realcugan-ncnn-vulkan" && !(-1..=3).contains(&denoise) {
        return Err("invalid Real-CUGAN denoise".into());
    }
    if job.requested_scale.is_none() && job.resize_mode != "none"
        && (job.resize_mode != "exact" || job.width == 0 || job.height == 0)
    {
        return Err("invalid APNG resize settings".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(job.timeout_ms))
        .ok_or("APNG timeout is too large")?;
    let cancel = Cancellation::register(id)?;
    let source = fs::canonicalize(&job.input_path).map_err(|e| format!("APNG source: {e}"))?;
    if !source.is_file() {
        return Err("APNG source is not a regular file".into());
    }
    let mut metadata = crate::media::apng::metadata::read(&source, || {
        if cancel.is_cancelled() {
            return Err("APNG processing cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("APNG processing timed out".into());
        }
        Ok(())
    })?;
    let (scale, resize_mode, output_width, output_height, output_path) =
        if let Some(requested_scale) = job.requested_scale {
            let layout = crate::media::apng::geometry::plan(&crate::media::apng::geometry::Request {
                source_width: i64::from(metadata.width),
                source_height: i64::from(metadata.height),
                requested_scale,
                custom_width: job.custom_width.map(i64::from),
                custom_height: job.custom_height.map(i64::from),
            })?;
            let label = job.scale_label.as_deref().ok_or("APNG scale label is missing")?;
            if label.contains(['/', '\\']) {
                return Err("invalid animation scale".into());
            }
            let input = std::path::absolute(&job.input_path).map_err(|e| format!("APNG source: {e}"))?;
            let filename = input.file_name().and_then(|name| name.to_str())
                .ok_or("animation filename is invalid")?;
            let (base, ext) = filename.rsplit_once('.').unwrap_or(("", ""));
            let suffix = if job.custom_width.is_some() {
                format!("{}x{}", layout.width, layout.height)
            } else {
                format!("{label}x")
            };
            let output = input.parent().ok_or("animation directory missing")?
                .join(format!("{base}_{suffix}_{}n_W2xEX.{ext}", job.naming_denoise.unwrap_or(job.denoise)));
            (layout.scale, layout.resize_mode, layout.width, layout.height, output)
        } else {
            (job.scale, job.resize_mode.clone(), job.width, job.height, PathBuf::from(&job.output_path))
        };
    let work = Workspace {
        path: workspace()?,
        retain: Cell::new(false),
    };
    let mut input = work.path.join("frames");
    fs::create_dir(&input).map_err(|e| format!("frame directory: {e}"))?;
    let decoding_source = work.path.join("source.png");
    crate::media::apng::metadata::decoding_copy(&source, &decoding_source, || {
        if cancel.is_cancelled() {
            return Err("APNG processing cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("APNG processing timed out".into());
        }
        Ok(())
    })?;
    let copied = crate::media::apng::metadata::read(&decoding_source, || {
        if cancel.is_cancelled() {
            return Err("APNG processing cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("APNG processing timed out".into());
        }
        Ok(())
    })?;
    if copied.width != metadata.width
        || copied.height != metadata.height
        || copied.default_is_frame != metadata.default_is_frame
        || copied.delays != metadata.delays
    {
        return Err("APNG metadata changed while preparing the source".into());
    }
    crate::media::apng::codec::compatible_profile(&source, &mut metadata);
    let timing = &metadata.delays;
    let frame_count = timing.len() + usize::from(!metadata.default_is_frame);
    let (width, height) = (metadata.width, metadata.height);
    if metadata.default_is_frame {
        let args = vec![
            "-v".into(),
            "error".into(),
            "-nostdin".into(),
            "-f".into(),
            "apng".into(),
            "-ignore_loop".into(),
            "1".into(),
            "-i".into(),
            path_string(&decoding_source)?,
            "-map".into(),
            "0:v:0".into(),
            "-fps_mode".into(),
            "passthrough".into(),
            "-frames:v".into(),
            (frame_count + 1).to_string(),
            "-start_number".into(),
            "1".into(),
            path_string(&input.join("%08d.png"))?,
        ];
        work.command(Path::new("ffmpeg"), &args, deadline, &cancel)?;
    } else {
        crate::media::apng::codec::extract(&decoding_source, &input, &metadata, deadline, &cancel)?;
    }
    checked_frames(&input, frame_count)?;
    let (gpu, tile, mut threads, tta, model, always_use_2x) =
        if let Some(settings) = &job.engine_settings {
            (
                settings.gpu.clone(),
                Some(settings.tile.to_string()),
                Some(settings.threads.clone()),
                settings.tta,
                plan.as_ref()
                    .map_or_else(|| settings.model.clone(), |plan| plan.model.clone()),
                settings.always_use_2x,
            )
        } else {
            let mut gpu = None;
            let mut tile = None;
            let mut threads = None;
            let mut tta = false;
            let mut options = options.iter();
            while let Some(option) = options.next() {
                match option.as_str() {
                    "-x" => tta = true,
                    "-g" => gpu = Some(options.next().ok_or("missing GPU option")?.clone()),
                    "-t" => tile = Some(options.next().ok_or("missing tile option")?.clone()),
                    "-j" => threads = Some(options.next().ok_or("missing thread option")?.clone()),
                    _ => return Err(format!("unsupported animation option: {option}")),
                }
            }
            (
                gpu,
                tile,
                threads,
                tta,
                model_name.to_owned(),
                job.always_use_2x,
            )
        };
    if gpu_on_demand {
        if let Some(value) = threads.as_mut() {
            let parts: Vec<_> = value.split(':').collect();
            if parts.len() == 3 {
                *value = format!(
                    "{}:{}:{}",
                    parts[0],
                    parts[1].split(',').next().ok_or("invalid engine threads")?,
                    parts[2]
                );
            }
        }
    }
    let exchange = if gpu_on_demand {
        Some(match &job.gpu_devices {
            Some(devices) => crate::engines::still::srmd::gpu::Lease::selected(
                id, engine_name, devices.clone(),
            ),
            None => crate::engines::still::srmd::gpu::Lease::register(id)?,
        })
    } else {
        None
    };
    let progress = crate::media::apng::progress::Lease::register(id, frame_count)?;
    let engine = EngineRequest {
        id: id.to_owned(),
        engine: engine_name.to_owned(),
        input: input.clone(),
        workspace: work.path.clone(),
        expected_frames: frame_count,
        scale,
        denoise,
        model,
        tta,
        always_use_2x,
        threads,
        retry_count,
        force_retry_count: 0,
        caffe: job
            .engine_settings
            .as_ref()
            .and_then(|settings| settings.caffe.clone()),
        converter: job
            .engine_settings
            .as_ref()
            .and_then(|s| s.converter.clone()),
        converter_devices: job
            .engine_settings
            .as_ref()
            .map_or_else(Vec::new, |s| s.devices.clone()),
        anime: job.engine_settings.as_ref().and_then(|s| s.anime.clone()),
    };
    let result = engine::run_with_progress(
        application,
        &engine,
        deadline,
        &cancel,
        &mut |pass| {
            if cancel.is_cancelled() {
                return Err("APNG processing cancelled".into());
            }
            if let Some(exchange) = exchange.as_ref() {
                let remaining = deadline
                    .saturating_duration_since(Instant::now())
                    .as_millis()
                    .min(60_000) as u64;
                if remaining == 0 {
                    return Err("APNG processing timed out".into());
                }
                let (gpu, tile) = exchange.request(pass, &cancel, remaining)?;
                if cancel.is_cancelled() {
                    return Err("APNG processing cancelled".into());
                }
                Ok(Device {
                    gpu: Some(gpu),
                    tile: Some(tile),
                })
            } else {
                Ok(Device {
                    gpu: gpu.clone(),
                    tile: tile.clone(),
                })
            }
        },
        &mut |pass, passes, attempt, source, output, complete| {
            if cancel.is_cancelled() {
                return Err("APNG processing cancelled".into());
            }
            if complete {
                restore_alpha(&work, source, output, frame_count, deadline, &cancel)?;
            }
            progress.pass(pass, passes, attempt, output, complete)
        },
    );
    let result = match result {
        Ok(result) => result,
        Err(error) => {
            if error.contains("cleanup unconfirmed") {
                work.retain.set(true);
            }
            return Err(error);
        }
    };
    input = result.frames;
    let scale = result.scale;
    let target = if resize_mode == "exact" {
        Some((output_width, output_height))
    } else if scale != engine.scale {
        Some((
            width.checked_mul(engine.scale).ok_or("width overflow")?,
            height.checked_mul(engine.scale).ok_or("height overflow")?,
        ))
    } else {
        None
    };
    if let Some((w, h)) = target {
        let mut args = vec!["-resize".into(), format!("{w}x{h}!")];
        for n in 1..=frame_count {
            let frame = input.join(format!("{n:08}.png"));
            if sixteen_bit(&frame)? {
                let resized = work.path.join(format!("resize-{n:08}.png"));
                let argv = vec![
                    "-v".into(),
                    "error".into(),
                    "-nostdin".into(),
                    "-y".into(),
                    "-i".into(),
                    path_string(&frame)?,
                    "-frames:v".into(),
                    "1".into(),
                    "-vf".into(),
                    format!("format=rgba64be,scale={w}:{h}:flags=lanczos,format=rgba64be"),
                    "-c:v".into(),
                    "png".into(),
                    "-pix_fmt".into(),
                    "rgba64be".into(),
                    "-update".into(),
                    "1".into(),
                    path_string(&resized)?,
                ];
                work.command(Path::new("ffmpeg"), &argv, deadline, &cancel)?;
                if !sixteen_bit(&resized)? {
                    return Err("APNG resize lost 16-bit precision".into());
                }
                fs::rename(resized, frame).map_err(|e| format!("APNG resize: {e}"))?;
            } else {
                args.push(path_string(&frame)?);
            }
        }
        if args.len() > 2 {
            work.command(Path::new("mogrify"), &args, deadline, &cancel)?;
        }
    }
    let assembled = work.path.join("assembled.png");
    crate::media::apng::codec::assemble(&input, &assembled, &metadata, deadline, &cancel)?;
    let encoded = crate::media::apng::metadata::read(&assembled, || {
        if cancel.is_cancelled() {
            return Err("APNG processing cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("APNG processing timed out".into());
        }
        Ok(())
    })?;
    if encoded.delays.as_slice() != timing.as_slice()
        || encoded.default_is_frame != metadata.default_is_frame
        || encoded.colors != metadata.colors
    {
        return Err("assembled APNG metadata differs".into());
    }
    publish(&assembled, &output_path, &cancel)?;
    let mut outcome = match job.finish.as_ref() {
        Some(policy) => crate::media::gif::policy::finish(
            id,
            Path::new(&job.input_path),
            &output_path,
            Some(policy),
        )
        .map_err(|error| format!("{error}; published APNG was at {}", output_path.display())),
        None => Ok(json!({"output_path": output_path})),
    }?;
    if metadata.dropped_metadata {
        outcome["message"] = json!("Some APNG color or image metadata was not retained.");
    }
    Ok(outcome)
}
