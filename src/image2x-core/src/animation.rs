//! Animation media operations; model inference remains with the existing callers.
use crate::frame_cancel::Cancellation;
use crate::gif_media::{command, workspace};
use serde::Deserialize;
use serde_json::{json, Value};
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

/// Operations use individual arguments, never shell command strings.
#[derive(Debug, Deserialize)]
#[serde(tag = "operation", rename_all = "snake_case")]
pub enum AnimationRequest {
    Detect {
        input: String,
    },
    Duration {
        input: String,
    },
    FrameDigits {
        input: String,
    },
    Split {
        input: String,
        folder: String,
        format: String,
    },
    AssembleGif {
        input: String,
        folder: String,
        output: String,
        delay: i32,
        geometry: String,
    },
    AssembleApng {
        input: String,
        folder: String,
        output: String,
        geometry: String,
    },
    Optimize {
        input: String,
        output: String,
    },
}

// The workspace outlives each supervised child and is removed only after it is reaped.
struct Workspace(PathBuf);
impl Drop for Workspace {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn text(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "path is not UTF-8".into())
}
fn animated_png(path: &Path) -> Result<bool, String> {
    let mut f = File::open(path).map_err(|e| format!("PNG open: {e}"))?;
    let mut header = [0; 8];
    f.read_exact(&mut header)
        .map_err(|e| format!("PNG header: {e}"))?;
    if header != *b"\x89PNG\r\n\x1a\n" {
        return Ok(false);
    }
    loop {
        f.read_exact(&mut header)
            .map_err(|e| format!("PNG chunk: {e}"))?;
        let size = u32::from_be_bytes([header[0], header[1], header[2], header[3]]);
        match &header[4..] {
            b"acTL" => return Ok(true),
            b"IDAT" | b"IEND" => return Ok(false),
            _ => {
                f.seek(SeekFrom::Current(i64::from(size) + 4))
                    .map_err(|e| format!("PNG chunk: {e}"))?;
            }
        }
    }
}
fn apng_timing(path: &Path) -> Result<Vec<(u16, u16)>, String> {
    let mut f = File::open(path).map_err(|e| format!("APNG open: {e}"))?;
    let mut header = [0; 8];
    f.read_exact(&mut header)
        .map_err(|e| format!("APNG header: {e}"))?;
    if header != *b"\x89PNG\r\n\x1a\n" {
        return Err("not a PNG".into());
    }
    let mut delays = Vec::new();
    loop {
        f.read_exact(&mut header)
            .map_err(|e| format!("APNG chunk: {e}"))?;
        let size = u32::from_be_bytes([header[0], header[1], header[2], header[3]]);
        if &header[4..] == b"IEND" {
            break;
        }
        if &header[4..] == b"fcTL" {
            if size != 26 {
                return Err("invalid APNG frame control".into());
            }
            let mut data = [0; 26];
            f.read_exact(&mut data)
                .map_err(|e| format!("APNG frame control: {e}"))?;
            let numerator = u16::from_be_bytes([data[20], data[21]]);
            let denominator = u16::from_be_bytes([data[22], data[23]]);
            delays.push((numerator, if denominator == 0 { 100 } else { denominator }));
            f.seek(SeekFrom::Current(4))
                .map_err(|e| format!("APNG chunk: {e}"))?;
        } else {
            f.seek(SeekFrom::Current(i64::from(size) + 4))
                .map_err(|e| format!("APNG chunk: {e}"))?;
        }
    }
    if delays.is_empty() {
        return Err("APNG has no frame controls".into());
    }
    Ok(delays)
}
fn gif_delays(
    input: &str,
    cwd: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Vec<u32>, String> {
    let args = [
        "-v",
        "error",
        "-f",
        "gif",
        "-ignore_loop",
        "1",
        "-min_delay",
        "0",
        "-default_delay",
        "0",
        "-select_streams",
        "v:0",
        "-show_packets",
        "-show_entries",
        "packet=duration",
        "-of",
        "json",
        "-i",
        input,
    ]
    .map(str::to_owned);
    let out = command(Path::new("ffprobe"), &args, cwd, deadline, cancel)?;
    let probe: Value = serde_json::from_str(&out).map_err(|e| format!("GIF timing: {e}"))?;
    probe["packets"]
        .as_array()
        .ok_or("GIF packets unavailable")?
        .iter()
        .map(|packet| {
            packet["duration"]
                .as_u64()
                .and_then(|v| u32::try_from(v).ok())
                .ok_or_else(|| "GIF frame duration unavailable".to_owned())
        })
        .collect()
}
fn gif_frame_count(
    input: &str,
    cwd: &Path,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<usize, String> {
    let args = [
        "-v",
        "error",
        "-f",
        "gif",
        "-ignore_loop",
        "1",
        "-count_frames",
        "-select_streams",
        "v:0",
        "-show_entries",
        "stream=nb_read_frames",
        "-of",
        "default=noprint_wrappers=1:nokey=1",
        "-i",
        input,
    ]
    .map(str::to_owned);
    let result = command(Path::new("ffprobe"), &args, cwd, deadline, cancel)?;
    let count = result
        .trim()
        .parse::<usize>()
        .map_err(|_| "GIF frame count unavailable")?;
    if count == 0 {
        return Err("GIF has no frames".into());
    }
    Ok(count)
}
fn frames(folder: &str) -> Result<Vec<PathBuf>, String> {
    let mut files = fs::read_dir(folder)
        .map_err(|e| format!("frame directory: {e}"))?
        .map(|entry| entry.map(|e| e.path()))
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("frame directory: {e}"))?;
    files.retain(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("png")) && p.is_file());
    files.sort();
    if files.is_empty() {
        return Err("no animation frames".into());
    }
    Ok(files)
}
/// Run one operation with cancellation shared with the frame supervisor.
pub(crate) fn run(id: &str, request: AnimationRequest) -> Result<Value, String> {
    let mut cancel = Cancellation::register(id)?;
    let deadline = Instant::now() + Duration::from_secs(3600);
    let work = Workspace(workspace()?);
    let cwd = &work.0;
    let result = match request {
        AnimationRequest::Detect { input } => json!({"animated": animated_png(Path::new(&input))?}),
        AnimationRequest::Duration { input } => {
            let delays = gif_delays(&input, cwd, deadline, &cancel)?;
            if delays.is_empty() {
                return Err("GIF has no frames".into());
            }
            json!({"duration": (delays.iter().map(|d| f64::from(*d)).sum::<f64>() / delays.len() as f64).round() as i32})
        }
        AnimationRequest::FrameDigits { input } => {
            let count = gif_frame_count(&input, cwd, deadline, &cancel)?;
            json!({"digits": count.to_string().len()})
        }
        AnimationRequest::Split {
            input,
            folder,
            format,
        } => {
            match fs::remove_dir_all(&folder) {
                Ok(()) => {}
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
                Err(e) => return Err(format!("frame directory cleanup: {e}")),
            }
            fs::create_dir_all(&folder).map_err(|e| format!("frame directory: {e}"))?;
            let digits = if format == "gif" {
                gif_frame_count(&input, cwd, deadline, &cancel)?
                    .to_string()
                    .len()
            } else {
                8
            };
            let output = text(&Path::new(&folder).join(format!("%0{digits}d.png")))?;
            let mut args = vec!["-v".into(), "error".into(), "-nostdin".into()];
            if format == "gif" {
                args.extend(["-ignore_loop".into(), "1".into()]);
            } else if format != "apng" {
                return Err("unknown animation format".into());
            }
            args.extend([
                "-i".into(),
                input,
                "-vsync".into(),
                "0".into(),
                "-start_number".into(),
                "0".into(),
                output,
            ]);
            command(Path::new("ffmpeg"), &args, cwd, deadline, &cancel)?;
            json!({"frames": frames(&folder)?.len()})
        }
        AnimationRequest::AssembleGif {
            input,
            folder,
            output,
            delay,
            geometry,
        } => {
            let mut args = Vec::new();
            let files = frames(&folder)?;
            let delays = if input.is_empty() {
                vec![delay as u32; files.len()]
            } else {
                gif_delays(&input, cwd, deadline, &cancel)?
            };
            if delays.len() != files.len() {
                return Err("GIF timing and frame counts differ".into());
            }
            for (file, delay) in files.iter().zip(delays) {
                args.extend(["-delay".into(), delay.to_string(), text(file)?]);
            }
            if !geometry.is_empty() {
                args.extend(["-resize".into(), geometry]);
            }
            args.extend(["-loop".into(), "0".into(), "assembled.gif".into()]);
            command(Path::new("convert"), &args, cwd, deadline, &cancel)?;
            if cancel.complete() {
                return Err("animation processing cancelled".into());
            }
            fs::copy(cwd.join("assembled.gif"), &output).map_err(|e| format!("GIF output: {e}"))?;
            json!({})
        }
        AnimationRequest::AssembleApng {
            input,
            folder,
            output,
            geometry,
        } => {
            let timing = apng_timing(Path::new(&input))?;
            let files = frames(&folder)?;
            if timing.len() != files.len() {
                return Err("APNG timing and frame counts differ".into());
            }
            for (index, (file, (numerator, denominator))) in files.iter().zip(timing).enumerate() {
                fs::copy(file, cwd.join(format!("{index:08}.png")))
                    .map_err(|e| format!("frame copy: {e}"))?;
                fs::write(
                    cwd.join(format!("{index:08}.txt")),
                    format!("delay={numerator}/{denominator}\n"),
                )
                .map_err(|e| format!("frame timing: {e}"))?;
            }
            if !geometry.is_empty() {
                let mut args = vec!["-resize".into(), geometry];
                for file in frames(text(cwd)?.as_str())? {
                    args.push(text(&file)?);
                }
                command(Path::new("mogrify"), &args, cwd, deadline, &cancel)?;
            }
            let args = vec![
                "assembled.png".into(),
                "00000000.png".into(),
                "-kp".into(),
                "-kc".into(),
                "-z1".into(),
                "-l0".into(),
            ];
            command(Path::new("apngasm"), &args, cwd, deadline, &cancel)?;
            if cancel.complete() {
                return Err("animation processing cancelled".into());
            }
            fs::copy(cwd.join("assembled.png"), &output)
                .map_err(|e| format!("APNG output: {e}"))?;
            json!({})
        }
        AnimationRequest::Optimize { input, output } => {
            command(
                Path::new("gifsicle"),
                &[
                    "-O3".into(),
                    "-i".into(),
                    input.clone(),
                    "-o".into(),
                    output.clone(),
                ],
                cwd,
                deadline,
                &cancel,
            )?;
            let smaller = fs::metadata(&output)
                .map_err(|e| format!("optimized GIF: {e}"))?
                .len()
                < fs::metadata(&input)
                    .map_err(|e| format!("original GIF: {e}"))?
                    .len();
            if cancel.complete() {
                return Err("animation processing cancelled".into());
            }
            if smaller {
                fs::remove_file(&input).map_err(|e| format!("original GIF: {e}"))?;
            } else {
                fs::remove_file(&output).map_err(|e| format!("optimized GIF: {e}"))?;
            }
            json!({"output": if smaller { output } else { input }})
        }
    };
    if cancel.complete() {
        return Err("animation processing cancelled".into());
    }
    Ok(result)
}
