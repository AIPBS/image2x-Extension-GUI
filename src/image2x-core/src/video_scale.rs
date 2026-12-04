//! Video-frame scaling inside a workspace owned by the calling job.

use std::fs;
use std::path::Path;
use std::time::Instant;

use crate::animation_engine;
use crate::frame_cancel::Cancellation;

pub(crate) use crate::animation_engine::{Device, EngineRequest, EngineResult};

/// One enabled GPU and its tile size, in the order selected by the user.
#[derive(Debug, serde::Deserialize)]
pub(crate) struct VideoGpu {
    pub id: String,
    pub tile: u32,
}

/// Build the legacy folder-process GPU and thread arguments. The caller sets
/// `EngineRequest.threads` to the returned string and returns the device from
/// the per-pass selector. The entire group is passed to one child per pass.
pub(crate) fn multi_gpu(devices: &[VideoGpu], threads: u32) -> Result<(Device, String), String> {
    let count = u32::try_from(devices.len()).map_err(|_| "too many video GPUs")?;
    if count == 0 { return Err("no video GPUs are enabled".into()); }
    let per_gpu = (threads / count).max(1);
    let total = count.checked_mul(per_gpu).ok_or("video GPU thread count overflow")?;
    let gpu = devices.iter().map(|device| device.id.as_str()).collect::<Vec<_>>().join(",");
    let tile = devices.iter().map(|device| device.tile.to_string()).collect::<Vec<_>>().join(",");
    let workers = devices.iter().map(|_| per_gpu.to_string()).collect::<Vec<_>>().join(",");
    Ok((Device { gpu: Some(gpu), tile: Some(tile) }, format!("{total}:{workers}:{total}")))
}

fn path_text(path: &Path) -> Result<String, String> {
    path.to_str().map(str::to_owned).ok_or_else(|| "video frame path is not UTF-8".into())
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
            .read_info().map_err(|e| format!("video frame PNG: {e}"))?;
        let info = reader.info();
        if !matches!(info.color_type, png::ColorType::GrayscaleAlpha | png::ColorType::Rgba)
            && info.trns.is_none()
        {
            continue;
        }
        if cancellation.is_cancelled() { return Err("video scaling cancelled".into()); }
        if !created {
            fs::create_dir(&alpha_dir).map_err(|e| format!("video alpha workspace: {e}"))?;
            created = true;
        }
        let scaled = output.join(entry.file_name());
        let file = fs::File::open(&scaled).map_err(|e| format!("scaled video frame: {e}"))?;
        let reader = png::Decoder::new(std::io::BufReader::new(file))
            .read_info().map_err(|e| format!("scaled video PNG: {e}"))?;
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
            crate::gif_media::command(Path::new("ffmpeg"), &args, &alpha_dir, deadline, cancellation)?;
            crate::apng_codec::restore_16bit(&scaled, &mask, &restored)?;
            fs::remove_file(&mask).map_err(|e| format!("video alpha mask cleanup: {e}"))?;
        } else {
            // An 8-bit engine result cannot regain 16-bit color precision.
            let args = vec![
                path_text(&scaled)?, "(".into(), path_text(&input)?, "-alpha".into(),
                "extract".into(), "-resize".into(), format!("{width}x{height}!"), ")".into(),
                "-alpha".into(), "off".into(), "-compose".into(), "CopyOpacity".into(),
                "-composite".into(), format!("PNG32:{}", path_text(&restored)?),
            ];
            crate::gif_media::command(Path::new("convert"), &args, &alpha_dir, deadline, cancellation)?;
        }
        if cancellation.is_cancelled() { return Err("video scaling cancelled".into()); }
        if Instant::now() >= deadline { return Err("video scaling timed out".into()); }
        fs::rename(&restored, &scaled).map_err(|e| format!("restore video alpha: {e}"))?;
    }
    if created {
        if masks_created {
            fs::remove_dir(alpha_dir.join("masks")).map_err(|e| format!("video alpha mask cleanup: {e}"))?;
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
    progress: &mut dyn FnMut(usize, usize, u64, &Path, &Path, bool) -> Result<(), String>,
) -> Result<EngineResult, String> {
    let mut observe = |pass, passes, attempt, source: &Path, output: &Path, complete| {
            if complete {
                restore_alpha(source, output, &request.workspace, pass, attempt, deadline, cancellation)?;
            }
            progress(pass, passes, attempt, source, output, complete)
    };
    animation_engine::run_video(application, request, deadline, cancellation, select_device, &mut observe)
}
