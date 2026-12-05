//! Bounded GIF probing and frame extraction for the Linux media pipeline.
//!
//! Loop metadata is not read; the caller chooses the output loop policy.

use std::fs::{self, DirBuilder};
use std::io::Read;
#[cfg(unix)]
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Instant;

use serde::Deserialize;

use crate::engines::frame_process;
use crate::ipc::frame_cancel::Cancellation;

const MAX_FRAMES: usize = 4096;
const MAX_TOTAL_PIXELS: u64 = 1_000_000_000;
static NEXT_DIRECTORY: AtomicU64 = AtomicU64::new(0);

/// Frame delays are in GIF centiseconds, including zero delays.
#[derive(Debug)]
pub(crate) struct GifMetadata {
    pub(crate) width: u32,
    pub(crate) height: u32,
    pub(crate) delays: Vec<u32>,
}

/// A private workspace. Its owner must keep it alive while consuming the frames.
pub(crate) struct ExtractedGif {
    directory: PathBuf,
    retain_workspace: bool,
    pub(crate) metadata: GifMetadata,
}

impl ExtractedGif {
    /// Directory containing consecutively numbered PNG frames, starting at 1.
    pub(crate) fn frames(&self) -> PathBuf {
        self.directory.join("frames")
    }

    /// Retain the private workspace when a child may still be using it.
    pub(crate) fn retain(&mut self) {
        self.retain_workspace = true;
    }

    pub(crate) fn retain_if_unconfirmed(&mut self, error: String) -> String {
        if error.contains("process cleanup unconfirmed") {
            self.retain();
            format!(
                "{error}; workspace retained at {}",
                self.directory.display()
            )
        } else {
            error
        }
    }
}

impl Drop for ExtractedGif {
    fn drop(&mut self) {
        if !self.retain_workspace && !self.directory.as_os_str().is_empty() {
            // Children have already exited before this owner is returned or dropped.
            let _ = fs::remove_dir_all(&self.directory);
        }
    }
}

#[derive(Deserialize)]
struct Probe {
    streams: Vec<Stream>,
    packets: Vec<Packet>,
}

#[derive(Deserialize)]
struct Stream {
    width: u32,
    height: u32,
    time_base: String,
}

#[derive(Deserialize)]
struct Packet {
    duration: Option<u32>,
}

pub(crate) fn workspace() -> Result<PathBuf, String> {
    let root = std::env::temp_dir();
    for _ in 0..128 {
        let sequence = NEXT_DIRECTORY.fetch_add(1, Ordering::Relaxed);
        let path = root.join(format!("image2x-gif-{}-{sequence}", std::process::id()));
        // mkdir is exclusive and mode 0700 prevents other users from modifying
        // the owned tree while media children are running.
        #[cfg(unix)]
        let created = DirBuilder::new().mode(0o700).create(&path);
        #[cfg(not(unix))]
        let created = DirBuilder::new().create(&path);
        match created {
            Ok(()) => return Ok(path),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("workspace creation: {e}")),
        }
    }
    Err("unable to reserve a unique GIF workspace".into())
}

pub(crate) fn command(
    executable: &Path,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
) -> Result<String, String> {
    // The shared supervisor owns and reaps the process group and its pipe
    // readers before returning, including on cancellation or deadline expiry.
    let result = frame_process::run(executable, args, cwd, deadline, cancellation);
    if result.started && !result.finished {
        return Err(format!(
            "process cleanup unconfirmed for {}: {} {}",
            executable.display(),
            result.diagnostic,
            result.stderr
        ));
    }
    if !result.started
        || !result.finished
        || result.exit_code != Some(0)
        || !result.diagnostic.is_empty()
    {
        return Err(format!(
            "{}: {} {}",
            executable.display(),
            result.diagnostic,
            result.stderr
        ));
    }
    if cancellation.is_cancelled() {
        return Err("GIF processing cancelled".into());
    }
    Ok(result.stdout)
}

/// Restore the composited source alpha after an engine pass.
///
/// Some upscalers discard alpha. The pass input supplies the composited mask,
/// resized to the actual engine output dimensions.
pub(crate) fn restore_alpha(
    source: &Path,
    scaled: &Path,
    output: &Path,
    count: usize,
    deadline: Instant,
    cancellation: &Cancellation,
) -> Result<(), String> {
    fs::create_dir(output).map_err(|e| format!("alpha frame directory: {e}"))?;
    for number in 1..=count {
        let name = format!("{number:08}.png");
        let scaled_frame = scaled.join(&name);
        let mut header = [0; 24];
        fs::File::open(&scaled_frame)
            .and_then(|mut file| file.read_exact(&mut header))
            .map_err(|e| format!("scaled PNG header: {e}"))?;
        if header[..8] != *b"\x89PNG\r\n\x1a\n" || &header[12..16] != b"IHDR" {
            return Err("invalid scaled PNG header".into());
        }
        let width = u32::from_be_bytes([header[16], header[17], header[18], header[19]]);
        let height = u32::from_be_bytes([header[20], header[21], header[22], header[23]]);
        if width == 0 || height == 0 {
            return Err("invalid scaled PNG dimensions".into());
        }
        let path = |path: &Path| {
            path.to_str()
                .map(str::to_owned)
                .ok_or_else(|| "path is not UTF-8".to_owned())
        };
        let args = vec![
            path(&scaled_frame)?,
            "(".into(),
            path(&source.join(&name))?,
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
            path(&output.join(&name))?,
        ];
        command(Path::new("convert"), &args, output, deadline, cancellation)?;
    }
    Ok(())
}

/// Probe GIF packet durations and extract one composited PNG per packet.
///
/// The caller supplies the same cancellation token and absolute deadline used
/// by the surrounding job. The source is never deleted or modified. Timing
/// and extraction are limited to one play-through; loop metadata is not read.
pub(crate) fn extract(
    source: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
) -> Result<ExtractedGif, String> {
    let source = fs::canonicalize(source).map_err(|e| format!("GIF source: {e}"))?;
    if !source.is_file() {
        return Err("GIF source is not a regular file".into());
    }
    let directory = workspace()?;
    let mut result = ExtractedGif {
        directory,
        retain_workspace: false,
        metadata: GifMetadata {
            width: 0,
            height: 0,
            delays: Vec::new(),
        },
    };
    let input = source
        .to_str()
        .ok_or("GIF source path is not UTF-8")?
        .to_owned();
    let probe_args = [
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
        "-read_intervals",
        "%+#4097",
        "-show_packets",
        "-show_streams",
        "-show_entries",
        "stream=width,height,time_base:packet=duration",
        "-of",
        "json",
        "-i",
    ]
    .into_iter()
    .map(str::to_owned)
    .chain(std::iter::once(input.clone()))
    .collect::<Vec<_>>();
    let output = command(
        Path::new("ffprobe"),
        &probe_args,
        &result.directory,
        deadline,
        cancellation,
    )
    .map_err(|error| result.retain_if_unconfirmed(error))?;
    let probe: Probe = serde_json::from_str(&output).map_err(|e| format!("GIF metadata: {e}"))?;
    if probe.streams.len() != 1 || probe.packets.is_empty() || probe.packets.len() > MAX_FRAMES {
        return Err("GIF must have one video stream and 1 to 4096 frames".into());
    }
    let stream = &probe.streams[0];
    if stream.time_base != "1/100" || stream.width == 0 || stream.height == 0 {
        return Err("unsupported GIF dimensions or time base".into());
    }
    let pixels = u64::from(stream.width) * u64::from(stream.height);
    if pixels.saturating_mul(probe.packets.len() as u64) > MAX_TOTAL_PIXELS {
        return Err("GIF exceeds the extraction pixel budget".into());
    }
    let delays = probe
        .packets
        .into_iter()
        .map(|packet| {
            packet
                .duration
                .ok_or_else(|| "GIF frame duration is unavailable".to_owned())
        })
        .collect::<Result<Vec<_>, _>>()?;
    result.metadata = GifMetadata {
        width: stream.width,
        height: stream.height,
        delays,
    };
    fs::create_dir(result.frames()).map_err(|e| format!("frame directory: {e}"))?;
    let frame_limit = (result.metadata.delays.len() + 1).to_string();
    let extract_args = [
        "-v",
        "error",
        "-nostdin",
        "-f",
        "gif",
        "-ignore_loop",
        "1",
        "-min_delay",
        "0",
        "-default_delay",
        "0",
        "-i",
    ]
    .into_iter()
    .map(str::to_owned)
    .chain([
        input,
        "-map".into(),
        "0:v:0".into(),
        "-fps_mode".into(),
        "passthrough".into(),
        "-frames:v".into(),
        frame_limit,
        "-start_number".into(),
        "1".into(),
        "frames/%08d.png".into(),
    ])
    .collect::<Vec<_>>();
    command(
        Path::new("ffmpeg"),
        &extract_args,
        &result.directory,
        deadline,
        cancellation,
    )
    .map_err(|error| result.retain_if_unconfirmed(error))?;
    let frames = fs::read_dir(result.frames())
        .map_err(|e| format!("frame directory: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("frame directory: {e}"))?;
    if frames.len() != result.metadata.delays.len() {
        return Err("GIF frame count changed or extraction was incomplete".into());
    }
    for number in 1..=frames.len() {
        let path = result.frames().join(format!("{number:08}.png"));
        let metadata =
            fs::symlink_metadata(&path).map_err(|e| format!("missing extracted frame: {e}"))?;
        if !metadata.file_type().is_file() || metadata.len() == 0 {
            return Err(format!("invalid extracted frame: {}", path.display()));
        }
    }
    if cancellation.is_cancelled() {
        return Err("GIF processing cancelled".into());
    }
    Ok(result)
}
