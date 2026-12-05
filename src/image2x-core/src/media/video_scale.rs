//! Video-frame scaling inside a workspace owned by the calling job.

use std::fs;
use std::path::Path;
use std::time::Instant;

use crate::ipc::frame_cancel::Cancellation;
use crate::media::animation_engine;

pub(crate) use crate::media::animation_engine::{Device, EngineRequest, EngineResult};

/// One engine pass report: pass, pass count, attempt, input frames, output
/// frames and whether the pass completed.
pub(crate) type Progress<'a> =
    &'a mut dyn FnMut(usize, usize, u64, &Path, &Path, bool) -> Result<(), String>;

/// One enabled GPU and its tile size, in the order selected by the user.
#[derive(Clone, Debug, serde::Deserialize)]
pub struct VideoGpu {
    pub id: String,
    pub tile: u32,
}

/// Build the legacy folder-process GPU and thread arguments. The caller sets
/// `EngineRequest.threads` to the returned string and returns the device from
/// the per-pass selector. The entire group is passed to one child per pass.
pub(crate) fn multi_gpu(devices: &[VideoGpu], threads: u32) -> Result<(Device, String), String> {
    let count = u32::try_from(devices.len()).map_err(|_| "too many video GPUs")?;
    if count == 0 {
        return Err("no video GPUs are enabled".into());
    }
    let per_gpu = (threads / count).max(1);
    let total = count
        .checked_mul(per_gpu)
        .ok_or("video GPU thread count overflow")?;
    let gpu = devices
        .iter()
        .map(|device| device.id.as_str())
        .collect::<Vec<_>>()
        .join(",");
    let tile = devices
        .iter()
        .map(|device| device.tile.to_string())
        .collect::<Vec<_>>()
        .join(",");
    let workers = devices
        .iter()
        .map(|_| per_gpu.to_string())
        .collect::<Vec<_>>()
        .join(",");
    Ok((
        Device {
            gpu: Some(gpu),
            tile: Some(tile),
        },
        format!("{total}:{workers}:{total}"),
    ))
}

fn path_text(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "video frame path is not UTF-8".into())
}

fn restore_alpha(
    source: &Path,
    output: &Path,
    workspace: &Path,
    pass: usize,
    attempt: u64,
    deadline: Instant,
    cancellation: &Cancellation,
) -> Result<(), String> {
    let mut entries = fs::read_dir(source)
        .map_err(|e| format!("video frames: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("video frames: {e}"))?;
    entries.sort_by_key(|entry| entry.file_name());
    let alpha_dir = workspace.join(format!("video-alpha-{pass}-{attempt}"));
    let mut created = false;
    let mut masks_created = false;
    for (index, entry) in entries.into_iter().enumerate() {
        let input = entry.path();
        let file = fs::File::open(&input).map_err(|e| format!("video frame: {e}"))?;
        let reader = png::Decoder::new(std::io::BufReader::new(file))
            .read_info()
            .map_err(|e| format!("video frame PNG: {e}"))?;
        let info = reader.info();
        if !matches!(
            info.color_type,
            png::ColorType::GrayscaleAlpha | png::ColorType::Rgba
        ) && info.trns.is_none()
        {
            continue;
        }
        if cancellation.is_cancelled() {
            return Err("video scaling cancelled".into());
        }
        if !created {
            fs::create_dir(&alpha_dir).map_err(|e| format!("video alpha workspace: {e}"))?;
            created = true;
        }
        let scaled = output.join(entry.file_name());
        let file = fs::File::open(&scaled).map_err(|e| format!("scaled video frame: {e}"))?;
        let reader = png::Decoder::new(std::io::BufReader::new(file))
            .read_info()
            .map_err(|e| format!("scaled video PNG: {e}"))?;
        let width = reader.info().width;
        let height = reader.info().height;
        let restored = alpha_dir.join(entry.file_name());
        if reader.info().bit_depth == png::BitDepth::Sixteen {
            let mask_dir = alpha_dir.join("masks");
            if !masks_created {
                fs::create_dir(&mask_dir).map_err(|e| format!("video alpha masks: {e}"))?;
                masks_created = true;
            }
            let mask = mask_dir.join(format!("{index:08}.png"));
            let args = vec![
                "-v".into(), "error".into(), "-nostdin".into(), "-i".into(), path_text(&input)?,
                "-vf".into(), format!("format=rgba64be,alphaextract,scale={width}:{height}:flags=lanczos,format=gray16be"),
                "-c:v".into(), "png".into(), "-pix_fmt".into(), "gray16be".into(),
                "-frames:v".into(), "1".into(), path_text(&mask)?,
            ];
            crate::media::gif_media::command(
                Path::new("ffmpeg"),
                &args,
                &alpha_dir,
                deadline,
                cancellation,
            )?;
            crate::media::apng_codec::restore_16bit(&scaled, &mask, &restored)?;
            fs::remove_file(&mask).map_err(|e| format!("video alpha mask cleanup: {e}"))?;
        } else {
            // An 8-bit engine result cannot regain 16-bit color precision.
            let args = vec![
                path_text(&scaled)?,
                "(".into(),
                path_text(&input)?,
                "-alpha".into(),
                "extract".into(),
                "-resize".into(),
                format!("{width}x{height}!"),
                ")".into(),
                "-alpha".into(),
                "off".into(),
                "-compose".into(),
                "CopyOpacity".into(),
                "-composite".into(),
                format!("PNG32:{}", path_text(&restored)?),
            ];
            crate::media::gif_media::command(
                Path::new("convert"),
                &args,
                &alpha_dir,
                deadline,
                cancellation,
            )?;
        }
        if cancellation.is_cancelled() {
            return Err("video scaling cancelled".into());
        }
        if Instant::now() >= deadline {
            return Err("video scaling timed out".into());
        }
        fs::rename(&restored, &scaled).map_err(|e| format!("restore video alpha: {e}"))?;
    }
    if created {
        if masks_created {
            fs::remove_dir(alpha_dir.join("masks"))
                .map_err(|e| format!("video alpha mask cleanup: {e}"))?;
        }
        fs::remove_dir(&alpha_dir).map_err(|e| format!("video alpha cleanup: {e}"))?;
    }
    Ok(())
}

/// The caller reserves and retains the workspace, registers cancellation for the
/// job ID, and keeps it alive until the returned frames are consumed. The input
/// must be inside the workspace. Children and their pipes are reaped before
/// return; on unconfirmed cleanup the caller must retain the entire workspace.
pub(crate) fn run(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    select_device: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: Progress<'_>,
) -> Result<EngineResult, String> {
    if matches!(request.engine.as_str(), "waifu2x-converter" | "anime4k")
        && !request.converter_devices.is_empty()
    {
        return converter_batches(application, request, deadline, cancellation, progress);
    }
    let mut observe = |pass, passes, attempt, source: &Path, output: &Path, complete| {
        if complete {
            restore_alpha(
                source,
                output,
                &request.workspace,
                pass,
                attempt,
                deadline,
                cancellation,
            )?;
        }
        progress(pass, passes, attempt, source, output, complete)
    };
    animation_engine::run_video(
        application,
        request,
        deadline,
        cancellation,
        select_device,
        &mut observe,
    )
}

fn converter_batches(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancellation: &Cancellation,
    progress: Progress<'_>,
) -> Result<EngineResult, String> {
    let root = fs::canonicalize(&request.workspace).map_err(|e| format!("video workspace: {e}"))?;
    let input = fs::canonicalize(&request.input).map_err(|e| format!("video input: {e}"))?;
    if input == root || !input.starts_with(&root) {
        return Err("video frames must be inside their workspace".into());
    }
    let mut entries = fs::read_dir(&request.input)
        .map_err(|e| format!("video frames: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("video frames: {e}"))?;
    entries.sort_by_key(|entry| entry.file_name());
    if entries.len() != request.expected_frames || entries.is_empty() {
        return Err("video frame count does not match metadata".into());
    }
    let merged = request.workspace.join("converter-merged");
    fs::create_dir(&merged).map_err(|e| format!("reserve Converter output: {e}"))?;
    let count = request.converter_devices.len().min(entries.len());
    let mut batches = Vec::new();
    for (index, device) in request.converter_devices.iter().take(count).enumerate() {
        if cancellation.is_cancelled() {
            return Err("video processing cancelled".into());
        }
        let root = request.workspace.join(format!("converter-batch-{index}"));
        fs::create_dir(&root).map_err(|e| format!("reserve Converter batch: {e}"))?;
        let input = root.join("frames");
        fs::create_dir(&input).map_err(|e| format!("reserve Converter frames: {e}"))?;
        let mut names = Vec::new();
        for entry in entries.iter().skip(index).step_by(count) {
            if cancellation.is_cancelled() {
                return Err("video processing cancelled".into());
            }
            if !entry
                .file_type()
                .map_err(|e| format!("video frame: {e}"))?
                .is_file()
                || entry
                    .path()
                    .extension()
                    .and_then(|v| v.to_str())
                    .is_none_or(|v| !v.eq_ignore_ascii_case("png"))
            {
                return Err("video frame is not a regular file".into());
            }
            let mut source =
                fs::File::open(entry.path()).map_err(|e| format!("video frame: {e}"))?;
            let mut target = fs::OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(input.join(entry.file_name()))
                .map_err(|e| format!("reserve video frame: {e}"))?;
            std::io::copy(&mut source, &mut target)
                .map_err(|e| format!("copy video frame: {e}"))?;
            names.push(entry.file_name());
        }
        let batch = EngineRequest {
            id: format!("{}-processor-{index}", request.id),
            engine: request.engine.clone(),
            input,
            workspace: root,
            expected_frames: names.len(),
            scale: request.scale,
            denoise: request.denoise,
            model: request.model.clone(),
            tta: request.tta,
            always_use_2x: request.always_use_2x,
            threads: request.threads.clone(),
            retry_count: request.retry_count,
            force_retry_count: request.force_retry_count,
            converter: request.converter.clone(),
            converter_devices: Vec::new(),
            anime: request.anime.clone(),
            caffe: None,
        };
        batches.push((batch, device.clone(), names));
    }
    progress(0, 1, 1, &request.input, &request.workspace, false)?;
    let limit = animation_engine::parallel_limit(request.threads.as_deref(), batches.len())?;
    let results = std::thread::scope(|scope| {
        let mut results = Vec::new();
        let mut errors = Vec::new();
        for group in batches.chunks(limit) {
            if cancellation.is_cancelled() {
                break;
            }
            let workers: Vec<_> = group
                .iter()
                .map(|(batch, device, _)| {
                    scope.spawn(move || {
                        run(
                            application,
                            batch,
                            deadline,
                            cancellation,
                            &mut |_| {
                                Ok(Device {
                                    gpu: Some(device.id.clone()),
                                    tile: Some(device.tile.to_string()),
                                })
                            },
                            &mut |_, _, _, _, _, _| Ok(()),
                        )
                    })
                })
                .collect();
            for worker in workers {
                match worker.join() {
                    Ok(Ok(result)) => results.push(result),
                    Ok(Err(error)) => errors.push(error),
                    Err(_) => {
                        errors.push("Converter processor worker failed; cleanup unconfirmed".into())
                    }
                }
            }
            if !errors.is_empty() {
                break;
            }
        }
        if cancellation.is_cancelled() {
            errors.push("video processing cancelled".into());
        }
        if errors.is_empty() {
            Ok(results)
        } else {
            Err(errors.join("; "))
        }
    })?;
    for ((_, _, names), result) in batches.into_iter().zip(results) {
        for name in names {
            if cancellation.is_cancelled() {
                return Err("video processing cancelled".into());
            }
            fs::rename(result.frames.join(&name), merged.join(name))
                .map_err(|e| format!("collect Converter frame: {e}"))?;
        }
    }
    if cancellation.is_cancelled() {
        return Err("video processing cancelled".into());
    }
    progress(0, 1, 1, &request.input, &merged, true)?;
    if cancellation.is_cancelled() {
        return Err("video processing cancelled".into());
    }
    Ok(EngineResult {
        frames: merged,
        scale: request.scale,
    })
}
