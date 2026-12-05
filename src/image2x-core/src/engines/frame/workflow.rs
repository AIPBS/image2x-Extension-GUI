//! Interpolation passes within a workspace owned by the enclosing video job.

use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::time::Instant;

use serde::{Deserialize, Serialize};

use crate::engines::frame::job::{run_scoped, ScopedFailure};
use crate::ipc::frame_cancel::Cancellation;
use crate::ipc::protocol::FrameJob;
use crate::media::video_job_progress;

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Settings {
    pub engine: String,
    pub model: String,
    pub fps_multiple: u32,
    pub after_scale: bool,
    pub tta: bool,
    pub uhd: bool,
    pub gpu: Option<String>,
    pub gpu_ids: Vec<String>,
    pub threads: u32,
    #[serde(default)]
    pub multi_thread: bool,
    #[serde(default)]
    pub multi_gpu: bool,
    pub auto_adjust_threads: bool,
    pub tile: u32,
    pub attempts: u32,
}

pub(crate) struct Output {
    pub frames: PathBuf,
    pub frame_count: u32,
    pub digits: u32,
}

#[derive(Debug)]
pub(crate) enum Error {
    Engine(String),
    Fatal(String),
}

fn text(path: &Path) -> Result<String, Error> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| Error::Fatal("frame path is not UTF-8".into()))
}

fn options(settings: &Settings, uhd: bool, target: u32) -> Result<Vec<String>, Error> {
    let mut args = Vec::new();
    let threads = if settings.multi_thread {
        settings.threads
    } else {
        1
    };
    if matches!(
        settings.engine.as_str(),
        "rife-ncnn-vulkan" | "ifrnet-ncnn-vulkan"
    ) {
        if settings.tta {
            args.push("-x".into());
        }
        if uhd {
            args.push("-u".into());
        }
    }
    let mut ids = Vec::new();
    for value in settings.gpu_ids.iter().filter(|_| settings.multi_gpu) {
        let normalized = value.replace('，', ",").replace([' ', '　'], "");
        for id in normalized.split(',') {
            if !id.is_empty() && !ids.iter().any(|existing| existing == id) {
                ids.push(id.to_owned());
            }
        }
    }
    if ids.is_empty() {
        if let Some(gpu) = settings
            .gpu
            .as_deref()
            .map(str::trim)
            .filter(|gpu| !gpu.is_empty() && !gpu.eq_ignore_ascii_case("auto"))
            .filter(|_| !settings.multi_gpu)
        {
            args.extend(["-g".into(), gpu.into()]);
        }
        args.extend(["-j".into(), format!("{threads}:{threads}:{threads}")]);
    } else {
        let count = u32::try_from(ids.len()).map_err(|_| Error::Fatal("too many GPUs".into()))?;
        let each = (threads / count).max(1);
        let total = each
            .checked_mul(count)
            .ok_or_else(|| Error::Fatal("thread count overflow".into()))?;
        let workers = vec![each.to_string(); ids.len()].join(",");
        args.extend([
            "-g".into(),
            ids.join(","),
            "-j".into(),
            format!("{total}:{workers}:{total}"),
        ]);
    }
    if settings.engine == "dain-ncnn-vulkan" {
        let tiles = vec![settings.tile.to_string(); ids.len().max(1)].join(",");
        args.extend(["-t".into(), tiles, "-n".into(), target.to_string()]);
    }
    Ok(args)
}

pub(crate) struct RunRequest<'a> {
    pub application: &'a Path,
    pub settings: &'a Settings,
    pub input: &'a Path,
    pub workspace: &'a Path,
    pub deadline: Instant,
    pub cancel: &'a Cancellation,
    pub progress: &'a video_job_progress::Lease,
    pub reduced_threads: &'a AtomicBool,
}

/// The caller retains the workspace and cancellation lease until all returned
/// frames are consumed; the scoped runner reaps its child before returning.
pub(crate) fn run(request: RunRequest<'_>) -> Result<Output, Error> {
    let RunRequest {
        application,
        settings,
        input,
        workspace,
        deadline,
        cancel,
        progress,
        reduced_threads,
    } = request;
    let dain = settings.engine == "dain-ncnn-vulkan";
    if !matches!(
        settings.engine.as_str(),
        "rife-ncnn-vulkan" | "cain-ncnn-vulkan" | "dain-ncnn-vulkan" | "ifrnet-ncnn-vulkan"
    ) {
        return Err(Error::Fatal("unsupported frame engine".into()));
    }
    if settings.fps_multiple < 2
        || (!dain && !settings.fps_multiple.is_power_of_two())
        || settings.threads == 0
        || settings.attempts == 0
        || settings.attempts > crate::engines::frame::job::MAX_INTERPOLATION_ATTEMPTS
    {
        return Err(Error::Fatal("invalid interpolation settings".into()));
    }
    let mut entries = fs::read_dir(input)
        .map_err(|e| Error::Fatal(format!("input frames: {e}")))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| Error::Fatal(format!("input frames: {e}")))?;
    entries.sort_by_key(|entry| entry.file_name());
    let frames: Vec<_> = entries
        .into_iter()
        .filter(|entry| {
            let path = entry.path();
            path.extension().is_some_and(|ext| ext == "png") && path.is_file()
        })
        .collect();
    let count =
        u32::try_from(frames.len()).map_err(|_| Error::Fatal("too many input frames".into()))?;
    let target = count
        .checked_mul(settings.fps_multiple)
        .filter(|count| *count > 0)
        .ok_or_else(|| Error::Fatal("invalid target frame count".into()))?;
    let digits = target.to_string().len() as u32;
    let mut uhd = settings.uhd;
    if matches!(
        settings.engine.as_str(),
        "rife-ncnn-vulkan" | "ifrnet-ncnn-vulkan"
    ) && !uhd
    {
        let mut dimensions = None;
        for frame in &frames {
            if let Ok(file) = fs::File::open(frame.path()) {
                if let Ok(reader) = png::Decoder::new(std::io::BufReader::new(file)).read_info() {
                    dimensions = Some((reader.info().width, reader.info().height));
                    break;
                }
            }
        }
        let (width, height) =
            dimensions.ok_or_else(|| Error::Fatal("cannot inspect frame dimensions".into()))?;
        uhd = u64::from(width) * u64::from(height) >= 8_294_400;
        if uhd {
            progress.mark_automatic_uhd().map_err(Error::Fatal)?;
        }
    }
    let passes = if dain {
        1
    } else {
        settings.fps_multiple.ilog2() as usize
    };
    let attempts = if settings.auto_adjust_threads && settings.multi_thread {
        settings.attempts.max(6)
    } else {
        settings.attempts
    };
    let retries = attempts
        .checked_sub(1)
        .ok_or_else(|| Error::Fatal("invalid interpolation settings".into()))?;
    let mut source = input.to_path_buf();
    let mut current_count = count;
    for pass in 1..=passes {
        if cancel.is_cancelled() {
            return Err(Error::Fatal("interpolation cancelled".into()));
        }
        if Instant::now() >= deadline {
            return Err(Error::Fatal("interpolation timed out".into()));
        }
        let expected = current_count
            .checked_mul(if dain { settings.fps_multiple } else { 2 })
            .ok_or_else(|| Error::Fatal("frame count overflow".into()))?;
        let output = workspace.join(format!("interpolation-pass-{pass}"));
        fs::create_dir(&output)
            .map_err(|e| Error::Fatal(format!("interpolation workspace: {e}")))?;
        let mut args = options(settings, uhd, target)?;
        args.extend(["-f".into(), format!("%0{digits}d.png")]);
        let job = FrameJob {
            engine: settings.engine.clone(),
            model: match settings.engine.as_str() {
                "cain-ncnn-vulkan" => "cain".into(),
                "dain-ncnn-vulkan" => "best".into(),
                _ => settings.model.clone(),
            },
            input_path: text(&source)?,
            output_path: text(&output)?,
            args,
            timeout_ms: 1,
            expected_frames: expected,
            retry_count: retries,
        };
        progress
            .interpolation_pass(pass - 1, passes, &output, u64::from(expected), false)
            .map_err(Error::Fatal)?;
        match run_scoped(
            application,
            &job,
            deadline,
            cancel,
            settings.auto_adjust_threads,
            reduced_threads,
        ) {
            Ok(_) => {}
            Err(ScopedFailure::Engine(result)) => {
                return Err(Error::Engine(result.process.diagnostic))
            }
            Err(ScopedFailure::Fatal(result)) => {
                return Err(Error::Fatal(result.process.diagnostic))
            }
        }
        progress
            .interpolation_pass(pass - 1, passes, &output, u64::from(expected), true)
            .map_err(Error::Fatal)?;
        if source != input {
            fs::remove_dir_all(&source)
                .map_err(|e| Error::Fatal(format!("intermediate frame cleanup: {e}")))?;
        }
        source = output;
        current_count = expected;
    }
    Ok(Output {
        frames: source,
        frame_count: current_count,
        digits,
    })
}
