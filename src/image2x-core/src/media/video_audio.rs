//! SoX postprocessing and its owned temporary files.

use std::fs::{self, DirBuilder};
#[cfg(unix)]
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Instant;

use crate::ipc::frame_cancel::Cancellation;
use crate::media::video_media::{canonical_file, execute, output_path, text};

static NEXT: AtomicU64 = AtomicU64::new(0);

struct Workspace(PathBuf);

impl Workspace {
    fn new() -> Result<Self, String> {
        for _ in 0..128 {
            let name = format!(
                "image2x-audio-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            );
            let path = std::env::temp_dir().join(name);
            #[cfg(unix)]
            let created = DirBuilder::new().mode(0o700).create(&path);
            #[cfg(not(unix))]
            let created = DirBuilder::new().create(&path);
            match created {
                Ok(()) => return Ok(Self(path)),
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(e) => return Err(format!("audio workspace: {e}")),
            }
        }
        Err("unable to create audio workspace".into())
    }
}

impl Drop for Workspace {
    fn drop(&mut self) {
        // The process supervisor has joined the child before the workspace drops.
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn process(
    input: &Path,
    output: &Path,
    level: f64,
    workspace: &Workspace,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    if !level.is_finite() || !(0.0..=1.0).contains(&level) {
        return Err("audio denoise level must be between 0 and 1".into());
    }
    let profile = workspace.0.join("noise.prof");
    execute(
        "sox",
        &[
            text(input)?,
            "-n".into(),
            "noiseprof".into(),
            text(&profile)?,
        ],
        &workspace.0,
        deadline,
        cancel,
    )?;
    execute(
        "sox",
        &[
            text(input)?,
            text(output)?,
            "noisered".into(),
            text(&profile)?,
            level.to_string(),
        ],
        &workspace.0,
        deadline,
        cancel,
    )?;
    Ok(())
}

pub(crate) fn denoise(
    input: &str,
    output: &str,
    level: f64,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    let input = canonical_file(input)?;
    let output = output_path(output)?;
    if input == output {
        return Err("output must differ from input".into());
    }
    let workspace = Workspace::new()?;
    process(&input, &output, level, &workspace, deadline, cancel)
}

/// Holds denoised audio until assembly has completed and the child has exited.
pub(crate) struct PreparedAudio {
    pub(crate) path: PathBuf,
    _workspace: Workspace,
}

pub(crate) fn prepare(
    input: &str,
    level: f64,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<PreparedAudio, String> {
    let input = canonical_file(input)?;
    let extension = input.extension().ok_or("audio file extension is missing")?;
    let workspace = Workspace::new()?;
    let output = workspace.0.join("denoised").with_extension(extension);
    process(&input, &output, level, &workspace, deadline, cancel)?;
    Ok(PreparedAudio {
        path: output,
        _workspace: workspace,
    })
}

pub(crate) fn optional(
    input: Option<&str>,
    level: Option<f64>,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(Option<PreparedAudio>, Option<String>), String> {
    let (Some(input), Some(level)) = (input, level) else {
        return Ok((None, None));
    };
    match prepare(input, level, deadline, cancel) {
        Ok(audio) => Ok((Some(audio), None)),
        Err(error) if cancel.is_cancelled() || Instant::now() >= deadline => Err(error),
        Err(error) => Ok((
            None,
            Some(format!(
                "Audio denoise failed; original audio retained: {error}"
            )),
        )),
    }
}
