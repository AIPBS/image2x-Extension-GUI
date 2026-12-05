//! Video probing and FFmpeg media operations, independent of model execution.

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

use crate::engines::frame_process;
use crate::ipc::frame_cancel::Cancellation;

/// Media operation received from the presentation layer.
#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum VideoMediaRequest {
    Probe {
        input_path: String,
        timeout_ms: u64,
    },
    ExtractFrames {
        input_path: String,
        output_directory: String,
        fps: String,
        digits: u32,
        start_seconds: Option<u32>,
        duration_seconds: Option<u32>,
        timeout_ms: u64,
    },
    ExtractAudio {
        input_path: String,
        output_path: String,
        timeout_ms: u64,
    },
    DenoiseAudio {
        input_path: String,
        output_path: String,
        level: f64,
        timeout_ms: u64,
    },
    Convert {
        input_path: String,
        output_path: String,
        options: Vec<String>,
        timeout_ms: u64,
    },
    AssembleFrames {
        frame_directory: String,
        output_path: String,
        audio_path: Option<String>,
        #[serde(default)]
        denoise_level: Option<f64>,
        fps: String,
        digits: u32,
        options: Vec<String>,
        timeout_ms: u64,
    },
    AssembleClips {
        clips: Vec<String>,
        output_path: String,
        audio_path: Option<String>,
        #[serde(default)]
        denoise_level: Option<f64>,
        options: Vec<String>,
        timeout_ms: u64,
    },
}

pub(crate) fn canonical_file(path: &str) -> Result<PathBuf, String> {
    let path = fs::canonicalize(path).map_err(|e| format!("input: {e}"))?;
    if !path.is_file() {
        return Err("input is not a regular file".into());
    }
    Ok(path)
}

pub(crate) fn output_path(path: &str) -> Result<PathBuf, String> {
    let path = Path::new(path);
    let parent = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let parent = fs::canonicalize(parent).map_err(|e| format!("output directory: {e}"))?;
    Ok(parent.join(path.file_name().ok_or("output filename is missing")?))
}

pub(crate) fn text(path: &Path) -> Result<String, String> {
    let value = path.to_str().ok_or("path is not UTF-8")?;
    #[cfg(windows)]
    {
        // Restore the drive/UNC syntax used by the existing Qt callers after
        // canonicalization has added the Windows verbatim-path prefix.
        if let Some(unc) = value.strip_prefix(r"\\?\UNC\") {
            return Ok(format!(r"\\{unc}"));
        }
        if let Some(drive) = value.strip_prefix(r"\\?\") {
            return Ok(drive.to_owned());
        }
    }
    Ok(value.to_owned())
}

pub(crate) fn execute(
    program: &str,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<String, String> {
    // The supervisor retains and reaps the child process group and both pipe
    // readers until it has finished, including cancellation and timeout paths.
    #[cfg(windows)]
    let executable = {
        let relative = match program {
            "ffprobe" => Some("ffprobe_waifu2xEX.exe"),
            "ffmpeg" => Some("ffmpeg_waifu2xEX.exe"),
            "sox" => Some("SoX/sox_waifu2xEX.exe"),
            _ => None,
        };
        match relative {
            Some(relative) => std::env::current_exe()
                .map_err(|e| format!("backend executable: {e}"))?
                .parent()
                .ok_or("backend directory unavailable")?
                .join(relative),
            None => PathBuf::from(program),
        }
    };
    #[cfg(not(windows))]
    let executable = PathBuf::from(program);
    let result = frame_process::run(&executable, args, cwd, deadline, cancel);
    if result.started && !result.finished {
        return Err(format!(
            "{program}: process cleanup unconfirmed: {} {}",
            result.diagnostic, result.stderr
        ));
    }
    if !result.started
        || !result.finished
        || result.exit_code != Some(0)
        || !result.diagnostic.is_empty()
    {
        return Err(format!(
            "{program}: {} {}",
            result.diagnostic, result.stderr
        ));
    }
    if cancel.is_cancelled() {
        return Err("video media operation cancelled".into());
    }
    Ok(result.stdout)
}

pub(crate) fn probe(
    input: &str,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Value, String> {
    let input = canonical_file(input)?;
    let cwd = input.parent().ok_or("input directory is missing")?;
    let args = vec![
        "-v".into(), "error".into(), "-select_streams".into(), "v:0".into(),
        "-show_entries".into(),
        "stream=width,height,avg_frame_rate,r_frame_rate,nb_frames,bit_rate:format=duration,bit_rate".into(),
        "-of".into(), "json".into(), "-i".into(), text(&input)?,
    ];
    let output = execute("ffprobe", &args, cwd, deadline, cancel)?;
    let value: Value = serde_json::from_str(&output).map_err(|e| format!("video metadata: {e}"))?;
    let stream = value
        .get("streams")
        .and_then(Value::as_array)
        .and_then(|streams| streams.first())
        .ok_or("video stream is unavailable")?;
    let format = value.get("format").unwrap_or(&Value::Null);
    Ok(json!({
        "width": stream.get("width").and_then(Value::as_u64),
        "height": stream.get("height").and_then(Value::as_u64),
        "avg_frame_rate": stream.get("avg_frame_rate").and_then(Value::as_str),
        "r_frame_rate": stream.get("r_frame_rate").and_then(Value::as_str),
        "frame_count": stream.get("nb_frames").and_then(Value::as_str),
        "video_bitrate": stream.get("bit_rate").and_then(Value::as_str),
        "duration": format.get("duration").and_then(Value::as_str),
        "format_bitrate": format.get("bit_rate").and_then(Value::as_str),
    }))
}

fn check_rate(rate: &str) -> Result<(), String> {
    let (num, den) = rate
        .split_once('/')
        .ok_or("frame rate must be a fraction")?;
    if num.parse::<u64>().unwrap_or(0) == 0 || den.parse::<u64>().unwrap_or(0) == 0 {
        return Err("frame rate must be positive".into());
    }
    Ok(())
}

fn pattern(digits: u32) -> Result<String, String> {
    if !(1..=12).contains(&digits) {
        return Err("frame filename width must be between 1 and 12".into());
    }
    Ok(format!("%0{digits}d.png"))
}

fn add(args: &mut Vec<String>, values: &[&str]) {
    args.extend(values.iter().map(|value| (*value).to_owned()));
}

/// Execute with a caller-owned cancellation token and absolute deadline.
///
/// No cancellation lock is held while supervised media processes run. The
/// caller retains its token until every operation and final publication finish.
pub(crate) fn run_scoped(
    request: &VideoMediaRequest,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Value, String> {
    if cancel.is_cancelled() || Instant::now() >= deadline {
        return Err("video media operation cancelled or timed out".into());
    }
    let result = match request {
        VideoMediaRequest::Probe { input_path, .. } => probe(input_path, deadline, &cancel)?,
        VideoMediaRequest::ExtractFrames {
            input_path,
            output_directory,
            fps,
            digits,
            start_seconds,
            duration_seconds,
            ..
        } => {
            if fps != "0.0" {
                check_rate(fps)?;
            }
            let input = canonical_file(input_path)?;
            let folder =
                fs::canonicalize(output_directory).map_err(|e| format!("frame directory: {e}"))?;
            if !folder.is_dir() {
                return Err("frame directory is unavailable".into());
            }
            let mut args = vec!["-v".into(), "error".into(), "-nostdin".into(), "-y".into()];
            if fps != "0.0" {
                args.extend(["-r".into(), fps.clone()]);
            }
            args.extend(["-i".into(), text(&input)?]);
            if let Some(start) = start_seconds {
                args.extend(["-ss".into(), start.to_string()]);
            }
            if let Some(duration) = duration_seconds {
                if *duration == 0 {
                    return Err("segment duration must be positive".into());
                }
                args.extend(["-t".into(), duration.to_string()]);
            }
            if fps != "0.0" {
                args.extend(["-r".into(), fps.clone()]);
            }
            args.push(pattern(*digits)?);
            execute("ffmpeg", &args, &folder, deadline, &cancel)?;
            json!({})
        }
        VideoMediaRequest::ExtractAudio {
            input_path,
            output_path: output,
            ..
        } => {
            let input = canonical_file(input_path)?;
            let output = output_path(output)?;
            if input == output {
                return Err("output must differ from input".into());
            }
            if output.exists() {
                fs::remove_file(&output).map_err(|e| format!("old audio: {e}"))?;
            }
            let cwd = output.parent().ok_or("output directory is missing")?;
            let args = vec![
                "-v".into(),
                "error".into(),
                "-nostdin".into(),
                "-y".into(),
                "-i".into(),
                text(&input)?,
                "-vn".into(),
                text(&output)?,
            ];
            execute("ffmpeg", &args, cwd, deadline, &cancel)?;
            json!({})
        }
        VideoMediaRequest::DenoiseAudio {
            input_path,
            output_path: output,
            level,
            ..
        } => {
            crate::media::video_audio::denoise(input_path, output, *level, deadline, &cancel)?;
            json!({})
        }
        VideoMediaRequest::Convert {
            input_path,
            output_path: output,
            options,
            ..
        } => {
            let input = canonical_file(input_path)?;
            let output = output_path(output)?;
            if input == output {
                return Err("output must differ from input".into());
            }
            let cwd = output.parent().ok_or("output directory is missing")?;
            let mut args = vec![
                "-v".into(),
                "error".into(),
                "-nostdin".into(),
                "-y".into(),
                "-i".into(),
                text(&input)?,
            ];
            args.extend(options.iter().cloned());
            args.push(text(&output)?);
            execute("ffmpeg", &args, cwd, deadline, &cancel)?;
            json!({})
        }
        VideoMediaRequest::AssembleFrames {
            frame_directory,
            output_path: output,
            audio_path,
            denoise_level,
            fps,
            digits,
            options,
            ..
        } => {
            check_rate(fps)?;
            let folder =
                fs::canonicalize(frame_directory).map_err(|e| format!("frame directory: {e}"))?;
            if !folder.is_dir() {
                return Err("frame directory is unavailable".into());
            }
            let output = output_path(output)?;
            if let Some(audio) = audio_path {
                if canonical_file(audio)? == output {
                    return Err("output must differ from audio".into());
                }
            }
            let mut args = vec!["-v".into(), "error".into(), "-nostdin".into(), "-y".into()];
            add(&mut args, &["-f", "image2", "-framerate"]);
            args.push(fps.clone());
            args.extend(["-i".into(), pattern(*digits)?]);
            let (denoised, warning) = crate::media::video_audio::optional(
                audio_path.as_deref(),
                *denoise_level,
                deadline,
                &cancel,
            )?;
            if let Some(audio) = audio_path {
                let audio = match &denoised {
                    Some(prepared) => prepared.path.clone(),
                    None => canonical_file(audio)?,
                };
                if audio == output {
                    return Err("output must differ from audio".into());
                }
                args.extend(["-i".into(), text(&audio)?]);
            }
            args.extend(["-r".into(), fps.clone()]);
            args.extend(options.iter().cloned());
            args.push(text(&output)?);
            execute("ffmpeg", &args, &folder, deadline, &cancel)?;
            json!({"warning": warning})
        }
        VideoMediaRequest::AssembleClips {
            clips,
            output_path: output,
            audio_path,
            denoise_level,
            options,
            ..
        } => {
            if let Some(audio) = audio_path {
                if canonical_file(audio)? == output_path(output)? {
                    return Err("output must differ from audio".into());
                }
            }
            let (denoised, warning) = crate::media::video_audio::optional(
                audio_path.as_deref(),
                *denoise_level,
                deadline,
                &cancel,
            )?;
            let prepared_path = denoised
                .as_ref()
                .map(|audio| text(&audio.path))
                .transpose()?;
            crate::media::video_clips::assemble(
                clips,
                output,
                prepared_path.as_deref().or(audio_path.as_deref()),
                options,
                deadline,
                &cancel,
            )?;
            json!({"warning": warning})
        }
    };
    if cancel.is_cancelled() {
        return Err("video media operation cancelled".into());
    }
    Ok(result)
}

/// Assembly's borrowed-scope entrypoint shares the same supervised media path.
pub(crate) fn run_with_cancel(
    request: &VideoMediaRequest,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Value, String> {
    run_scoped(request, deadline, cancel)
}

/// Execute a standalone request with its own cancellation registration.
pub fn run_request(id: &str, request: &VideoMediaRequest) -> Result<Value, String> {
    let timeout_ms = match request {
        VideoMediaRequest::Probe { timeout_ms, .. }
        | VideoMediaRequest::ExtractFrames { timeout_ms, .. }
        | VideoMediaRequest::ExtractAudio { timeout_ms, .. }
        | VideoMediaRequest::DenoiseAudio { timeout_ms, .. }
        | VideoMediaRequest::Convert { timeout_ms, .. }
        | VideoMediaRequest::AssembleFrames { timeout_ms, .. }
        | VideoMediaRequest::AssembleClips { timeout_ms, .. } => *timeout_ms,
    };
    if timeout_ms == 0 {
        return Err("video timeout must be positive".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(timeout_ms))
        .ok_or("video timeout is too large")?;
    let mut cancel = Cancellation::register(id)?;
    let result = run_scoped(request, deadline, &cancel)?;
    if cancel.complete() {
        return Err("video media operation cancelled".into());
    }
    Ok(result)
}
