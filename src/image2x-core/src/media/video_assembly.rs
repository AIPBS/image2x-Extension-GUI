//! Cancellable upscaling assembly and durable final disposition.

use std::fs::{self, DirBuilder, OpenOptions};
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::{json, Value};

use crate::ipc::frame_cancel::Cancellation;
use crate::media::video_media::{self, VideoMediaRequest};

static NEXT: AtomicU64 = AtomicU64::new(0);

#[derive(Debug, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Input {
    Frames {
        frame_directory: String,
        fps: String,
        digits: u32,
    },
    Clips {
        clips: Vec<String>,
    },
}

#[derive(Debug, Deserialize)]
pub struct Assembly {
    pub source: String,
    /// Private snapshot created by the coordinator before video processing.
    #[serde(default)]
    pub source_snapshot: Option<String>,
    pub dimensions: String,
    pub denoise: Option<i32>,
    pub input: Input,
    pub audio_path: Option<String>,
    pub denoise_level: Option<f64>,
    pub options: Vec<String>,
    pub timeout_ms: u64,
    /// Cache paths remain owned by the coordinator; keeping them disables original deletion.
    pub keep_cache: bool,
    pub delete_original: bool,
    pub replace_original: bool,
    pub trash_original: bool,
    pub trash_replaced: bool,
    pub output_directory: Option<String>,
    pub keep_name: bool,
    pub keep_parent: bool,
    pub overwrite: bool,
}

fn workspace(parent: &Path) -> Result<PathBuf, String> {
    for _ in 0..128 {
        let path = parent.join(format!(
            ".image2x-video-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        let mut builder = DirBuilder::new();
        #[cfg(unix)]
        {
            use std::os::unix::fs::DirBuilderExt;
            builder.mode(0o700);
        }
        match builder.create(&path) {
            Ok(()) => return Ok(path),
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("video workspace: {error}")),
        }
    }
    Err("unable to reserve video workspace".into())
}

fn validate_clips(clips: &[String]) -> Result<(), String> {
    if clips.is_empty() {
        return Err("no video clips to assemble".into());
    }
    let mut parent: Option<PathBuf> = None;
    for (index, clip) in clips.iter().enumerate() {
        let path = video_media::canonical_file(clip)?;
        if path.file_name().and_then(|name| name.to_str()) != Some(format!("{index}.mp4").as_str())
            || parent
                .as_ref()
                .is_some_and(|previous| path.parent() != Some(previous.as_path()))
        {
            return Err("video clips must be a complete ordered sequence".into());
        }
        parent = path.parent().map(Path::to_path_buf);
    }
    Ok(())
}

fn backup_existing(path: &Path, backup: &Path) -> Result<bool, String> {
    let metadata = match fs::symlink_metadata(path) {
        Ok(metadata) => metadata,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(error) => return Err(format!("video destination: {error}")),
    };
    if !metadata.file_type().is_file() {
        return Err("video destination is not a regular file".into());
    }
    match fs::hard_link(path, backup) {
        Ok(()) => {}
        Err(error) if error.kind() == io::ErrorKind::CrossesDevices => {
            let mut source =
                fs::File::open(path).map_err(|e| format!("video recovery source: {e}"))?;
            let mut target = OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(backup)
                .map_err(|e| format!("video destination recovery: {e}"))?;
            io::copy(&mut source, &mut target)
                .map_err(|e| format!("video destination recovery copy: {e}"))?;
            target
                .sync_all()
                .map_err(|e| format!("video destination recovery sync: {e}"))?;
        }
        Err(error) => return Err(format!("video destination recovery: {error}")),
    }
    fs::File::open(backup)
        .and_then(|file| file.sync_all())
        .map_err(|e| format!("video destination recovery sync: {e}"))?;
    Ok(true)
}

fn require_audio(path: &str, deadline: Instant, cancel: &Cancellation) -> Result<(), String> {
    let file = video_media::canonical_file(path)?;
    let cwd = file.parent().ok_or("video output directory missing")?;
    let args = vec![
        "-v".into(),
        "error".into(),
        "-select_streams".into(),
        "a".into(),
        "-show_entries".into(),
        "stream=codec_type".into(),
        "-of".into(),
        "json".into(),
        "-i".into(),
        video_media::text(&file)?,
    ];
    let output = video_media::execute("ffprobe", &args, cwd, deadline, cancel)?;
    let metadata: Value =
        serde_json::from_str(&output).map_err(|e| format!("video audio metadata: {e}"))?;
    if !metadata["streams"]
        .as_array()
        .is_some_and(|streams| !streams.is_empty())
    {
        return Err("assembled video is missing the selected audio".into());
    }
    Ok(())
}

fn move_target(job: &Assembly, output: &Path) -> Result<Option<PathBuf>, String> {
    let Some(directory) = &job.output_directory else {
        return Ok(None);
    };
    let mut folder = PathBuf::from(directory);
    if job.keep_parent {
        if let Some(name) = Path::new(&job.source).parent().and_then(Path::file_name) {
            folder.push(name.to_string_lossy().replace(':', " Drive"));
        }
    }
    let output_name = output
        .file_name()
        .and_then(|name| name.to_str())
        .ok_or("invalid video output name")?;
    let name = if job.keep_name {
        let original = Path::new(&job.source)
            .file_name()
            .and_then(|name| name.to_str())
            .ok_or("invalid video source name")?;
        let base = original.rsplit_once('.').map_or("", |(base, _)| base);
        let extension = output_name.rsplit_once('.').map_or("", |(_, ext)| ext);
        format!("{base}.{extension}")
    } else {
        output_name.to_owned()
    };
    Ok(Some(folder.join(name)))
}

pub(crate) fn run(id: &str, job: &Assembly) -> Result<Value, String> {
    if job.timeout_ms == 0 {
        return Err("video timeout must be positive".into());
    }
    let deadline = Instant::now()
        .checked_add(Duration::from_millis(job.timeout_ms))
        .ok_or("video timeout is too large")?;
    let cancel = Cancellation::register(id)?;
    run_inner(id, job, deadline, &cancel, false, false)
}

/// The caller owns the cancellation registration through this terminal stage.
/// Successful publication commits that registration before durable disposition.
pub(crate) fn run_scoped(
    id: &str,
    job: &Assembly,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Value, String> {
    run_inner(id, job, deadline, cancel, true, false)
}

/// Assemble interpolation-only output with the legacy VFI name.
pub(crate) fn run_interpolation_scoped(
    id: &str,
    job: &Assembly,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<Value, String> {
    run_inner(id, job, deadline, cancel, true, true)
}

fn run_inner(
    id: &str,
    job: &Assembly,
    deadline: Instant,
    cancel: &Cancellation,
    require_snapshot: bool,
    interpolation_only: bool,
) -> Result<Value, String> {
    if !cancel.owns_id(id)? {
        return Err("video assembly cancellation identity does not match the job".into());
    }
    if deadline <= Instant::now() {
        return Err("video assembly deadline expired".into());
    }
    let source = video_media::canonical_file(&job.source)?;
    let destructive = !job.keep_cache && (job.delete_original || job.replace_original);
    if destructive && require_snapshot && job.source_snapshot.is_none() {
        return Err("video source snapshot is required for destructive completion".into());
    }
    let snapshot = if job.source_snapshot.is_some() {
        let path = job
            .source_snapshot
            .as_deref()
            .ok_or("video source snapshot is missing")?;
        let snapshot = video_media::canonical_file(path)?;
        if snapshot == source {
            return Err("video source snapshot must be separate from the original".into());
        }
        #[cfg(unix)]
        {
            use std::os::unix::fs::MetadataExt;
            let a = fs::metadata(&source).map_err(|e| format!("video source: {e}"))?;
            let b = fs::metadata(&snapshot).map_err(|e| format!("video snapshot: {e}"))?;
            if a.dev() == b.dev() && a.ino() == b.ino() {
                return Err("video source snapshot must not alias the original".into());
            }
        }
        Some(snapshot)
    } else {
        None
    };
    let naming =
        crate::files::file_naming::video_output_name(&job.source, &job.dimensions, job.denoise)
            .map_err(|e| format!("video output name: {e}"))?;
    let output = if interpolation_only {
        let names = crate::files::file_naming::video_names(&job.source)
            .map_err(|e| format!("video output name: {e}"))?;
        video_media::output_path(
            names["vfi_output"]
                .as_str()
                .ok_or("video output name missing")?,
        )?
    } else {
        video_media::output_path(naming["path"].as_str().ok_or("video output name missing")?)?
    };
    if output == source {
        return Err("video output aliases the original".into());
    }
    if let Input::Clips { clips } = &job.input {
        validate_clips(clips)?;
    }
    let parent = output.parent().ok_or("video output directory missing")?;
    let work = workspace(parent)?;
    let staging = work.join("assembled.mp4");
    let staged_text = video_media::text(&staging)?;
    let mut options = Vec::new();
    let explicit_mapping = job
        .options
        .iter()
        .any(|option| option == "-map" || option.starts_with("-map=") || option == "-an");
    if job.audio_path.is_some() && !explicit_mapping {
        options.extend(["-map".into(), "0:v:0".into(), "-map".into(), "1:a:0".into()]);
    }
    if let Input::Clips { clips } = &job.input {
        let explicit_rate = job
            .options
            .iter()
            .any(|option| option == "-r" || option.starts_with("-r:") || option.starts_with("-r="));
        if !explicit_rate {
            let metadata = video_media::probe(&clips[0], deadline, cancel).map_err(|error| {
                format!("{error}; video workspace retained at {}", work.display())
            })?;
            if let Some(rate) = metadata["avg_frame_rate"].as_str() {
                let valid = rate
                    .split_once('/')
                    .is_some_and(|(numerator, denominator)| {
                        numerator.parse::<u64>().is_ok_and(|value| value > 0)
                            && denominator.parse::<u64>().is_ok_and(|value| value > 0)
                    });
                if valid {
                    options.extend(["-r".into(), rate.to_owned()]);
                }
            }
        }
    }
    options.extend(job.options.iter().cloned());
    let media = match &job.input {
        Input::Frames {
            frame_directory,
            fps,
            digits,
        } => VideoMediaRequest::AssembleFrames {
            frame_directory: frame_directory.clone(),
            output_path: staged_text.clone(),
            audio_path: job.audio_path.clone(),
            denoise_level: job.denoise_level,
            fps: fps.clone(),
            digits: *digits,
            options: options.clone(),
            timeout_ms: job.timeout_ms,
        },
        Input::Clips { clips } => VideoMediaRequest::AssembleClips {
            clips: clips.clone(),
            output_path: staged_text.clone(),
            audio_path: job.audio_path.clone(),
            denoise_level: job.denoise_level,
            options,
            timeout_ms: job.timeout_ms,
        },
    };
    let result = (|| -> Result<Value, String> {
        // The media supervisor owns and reaps child groups before it returns;
        // keep the workspace on failure because cleanup may be unconfirmed.
        let assembled = video_media::run_with_cancel(&media, deadline, cancel)?;
        let metadata = video_media::probe(&staged_text, deadline, cancel)?;
        if metadata["width"].as_u64().unwrap_or(0) == 0
            || metadata["height"].as_u64().unwrap_or(0) == 0
            || fs::metadata(&staging)
                .map_err(|e| format!("video output: {e}"))?
                .len()
                == 0
        {
            return Err("assembled video is invalid".into());
        }
        if job.audio_path.is_some() && !explicit_mapping {
            require_audio(&staged_text, deadline, cancel)?;
        }
        fs::File::open(&staging)
            .and_then(|file| file.sync_all())
            .map_err(|e| format!("video output sync: {e}"))?;
        let mut backups = Vec::new();
        if job.overwrite && backup_existing(&output, &work.join("previous-output"))? {
            backups.push(work.join("previous-output"));
        }
        if job.overwrite {
            if let Some(target) = move_target(job, &output)? {
                if target != output && backup_existing(&target, &work.join("previous-destination"))?
                {
                    backups.push(work.join("previous-destination"));
                }
            }
        }
        if !backups.is_empty() {
            fs::File::open(&work)
                .and_then(|directory| directory.sync_all())
                .map_err(|e| format!("video recovery directory sync: {e}"))?;
        }
        if let Some(snapshot) = snapshot.as_deref() {
            crate::media::video_real_identity::compare_current(
                &source, snapshot, deadline, cancel,
            )?;
        }
        // Keep an owned link to the previous files before atomic publication;
        // the cancellation lock only spans the final link or rename.
        cancel.commit(|| {
            if job.overwrite {
                let published = work.join("publish.mp4");
                fs::hard_link(&staging, &published).map_err(|e| format!("video staging: {e}"))?;
                fs::rename(&published, &output).map_err(|e| format!("video publication: {e}"))
            } else {
                fs::hard_link(&staging, &output).map_err(|e| format!("video publication: {e}"))
            }
        })?;
        let disposition = crate::files::file_movement::Movement::FinishImage {
            original: job.source.clone(),
            output: video_media::text(&output)?,
            delete_original: job.delete_original && !job.keep_cache,
            replace_original: job.replace_original && !job.keep_cache,
            trash_original: job.trash_original,
            trash_replaced: job.trash_replaced,
            output_directory: job.output_directory.clone(),
            keep_name: job.keep_name,
            keep_parent: job.keep_parent,
            overwrite: job.overwrite,
        };
        let outcome = match (destructive, snapshot.as_deref()) {
            (true, Some(snapshot)) => {
                crate::files::file_outcome::video(id, disposition, snapshot, &work, deadline)
            }
            _ => crate::files::file_outcome::movement(Some(id), disposition),
        }
        .map_err(|e| {
            format!(
                "video completion: {e}; inspect output at {}",
                output.display()
            )
        })?;
        let mut warnings = Vec::new();
        if let Some(warning) = assembled["warning"]
            .as_str()
            .filter(|message| !message.is_empty())
        {
            warnings.push(warning.to_owned());
        }
        for backup in &backups {
            warnings.push(format!("Previous video retained at {}", backup.display()));
        }
        Ok(
            json!({"status": outcome["status"], "output_path": outcome["output_path"],
            "warning": if warnings.is_empty() { None } else { Some(warnings.join("\n")) },
            "recovery": outcome["recovery"],
            "previous_outputs": backups, "source_identity_verified": snapshot.is_some()}),
        )
    })();
    match result {
        Ok(mut value) => {
            let cleanup = fs::remove_file(&staging).and_then(|()| {
                if value["previous_outputs"]
                    .as_array()
                    .is_some_and(Vec::is_empty)
                {
                    fs::remove_dir(&work)
                } else {
                    Ok(())
                }
            });
            if let Err(error) = cleanup {
                let message = format!("Video workspace retained at {}: {error}", work.display());
                let existing = value["warning"].as_str().unwrap_or("");
                value["warning"] = json!(if existing.is_empty() {
                    message
                } else {
                    format!("{existing}\n{message}")
                });
            }
            Ok(value)
        }
        Err(error) => Err(format!(
            "{error}; video workspace retained at {}",
            work.display()
        )),
    }
}
