//! GIF adapter for the shared animation engine and GPU exchange.

use std::path::{Path, PathBuf};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::ipc::protocol::GifRequest;
use crate::media::animation::engine::{self, Device, EngineRequest};

/// Frame directory with the frame count and scale its engine pass must reach.
pub(crate) struct Frames {
    pub path: PathBuf,
    pub count: usize,
    pub scale: u32,
}

/// The GPU exchange lease remains registered through every pass and retry;
/// its lock is not held while an engine child is running.
pub(crate) fn scale(
    application: &Path,
    id: &str,
    request: &GifRequest,
    frames: Frames,
    deadline: Instant,
    cancellation: &Cancellation,
    lease: Option<&crate::engines::still::srmd::gpu::Lease>,
) -> Result<(PathBuf, u32), String> {
    let Frames {
        path: input,
        count,
        scale,
    } = frames;
    let (gpu, tile, mut threads, tta, model, always_use_2x) =
        if let Some(settings) = &request.engine_settings {
            (
                settings.gpu.clone(),
                Some(settings.tile.to_string()),
                Some(settings.threads.clone()),
                settings.tta,
                settings.model.clone(),
                settings.always_use_2x,
            )
        } else {
            let mut gpu = None;
            let mut tile = None;
            let mut threads = None;
            let mut tta = false;
            let mut options = request.options.iter();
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
                request.model.clone(),
                request.always_use_2x,
            )
        };
    if request.uses_gpu_exchange() {
        if let Some(value) = threads.as_mut() {
            let parts: Vec<_> = value.split(':').collect();
            if parts.len() == 3 {
                *value = format!(
                    "{}:{}:{}",
                    parts[0],
                    parts[1].split(',').next().ok_or("invalid threads")?,
                    parts[2]
                );
            }
        }
    }
    let workspace = input.parent().ok_or("animation workspace is missing")?;
    let progress =
        crate::media::gif::progress::Lease::register(id, workspace.to_path_buf(), count)?;
    let result = engine::run_with_progress(
        application,
        &EngineRequest {
            id: id.to_owned(),
            engine: request.engine.clone(),
            input: input.to_path_buf(),
            workspace: workspace.to_path_buf(),
            expected_frames: count,
            scale,
            denoise: request.denoise,
            model,
            tta,
            always_use_2x,
            threads,
            retry_count: request.retry_count,
            force_retry_count: 0,
            caffe: request
                .engine_settings
                .as_ref()
                .and_then(|settings| settings.caffe.clone()),
            converter: request
                .engine_settings
                .as_ref()
                .and_then(|s| s.converter.clone()),
            converter_devices: request
                .engine_settings
                .as_ref()
                .map_or_else(Vec::new, |s| s.devices.clone()),
            anime: request
                .engine_settings
                .as_ref()
                .and_then(|s| s.anime.clone()),
        },
        deadline,
        cancellation,
        &mut |stage| {
            if let Some(lease) = lease {
                let remaining = deadline.saturating_duration_since(Instant::now());
                let timeout = u64::try_from(remaining.as_millis())
                    .unwrap_or(u64::MAX)
                    .min(60_000);
                let (gpu, tile) = lease.request(stage, cancellation, timeout)?;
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
        &mut |pass, _, attempt, source, output, completed| {
            progress.pass(pass, output)?;
            if completed {
                let alpha = workspace.join(format!("alpha-pass-{pass}-{attempt}"));
                crate::media::gif::media::restore_alpha(
                    source,
                    output,
                    &alpha,
                    count,
                    deadline,
                    cancellation,
                )?;
                for number in 1..=count {
                    let name = format!("{number:08}.png");
                    std::fs::rename(alpha.join(&name), output.join(&name))
                        .map_err(|error| format!("restore animation alpha: {error}"))?;
                }
                std::fs::remove_dir(&alpha).map_err(|error| format!("alpha cleanup: {error}"))?;
            }
            Ok(())
        },
    )?;
    Ok((result.frames, result.scale))
}
