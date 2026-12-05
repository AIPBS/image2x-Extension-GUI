//! Durable ownership evidence for a staged video segment.

use std::fs::{self, OpenOptions};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::real::identity::SourceStamp;

static NEXT: AtomicU64 = AtomicU64::new(0);

fn proof(clip: &Path) -> Result<PathBuf, String> {
    let name = clip.file_name().ok_or("video clip name missing")?;
    let mut name = name.to_os_string();
    name.push(".image2x-owned");
    Ok(clip.with_file_name(name))
}

pub(crate) fn proven(clip: &Path) -> Result<bool, String> {
    use std::os::unix::fs::MetadataExt;
    let identity = proof(clip)?;
    let clip_meta = match fs::symlink_metadata(clip) {
        Ok(value) => value,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(error) => return Err(format!("video clip ownership: {error}")),
    };
    let proof_meta = match fs::symlink_metadata(identity) {
        Ok(value) => value,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(error) => return Err(format!("video clip ownership: {error}")),
    };
    Ok(clip_meta.file_type().is_file()
        && proof_meta.file_type().is_file()
        && clip_meta.len() > 0
        && clip_meta.dev() == proof_meta.dev()
        && clip_meta.ino() == proof_meta.ino())
}

/// Move unproven data to a unique owned recovery directory, never overwrite it.
pub(crate) fn retain_unproven(clip: &Path, cancel: &Cancellation) -> Result<Vec<PathBuf>, String> {
    let parent = clip
        .parent()
        .and_then(Path::parent)
        .ok_or("video cache parent missing")?;
    let mut retained = Vec::new();
    for path in [clip.to_path_buf(), proof(clip)?] {
        let result = match fs::symlink_metadata(&path) {
            Ok(_) => cancel
                .run_if_active(|| {
                    crate::media::video::real::workspace::reserve::retain_directory(&path, parent)
                })
                .map(Some),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(None),
            Err(error) => Err(format!("video clip recovery: {error}")),
        };
        match result {
            Ok(Some(path)) => retained.push(path),
            Ok(None) => {}
            Err(error) => {
                let paths = retained
                    .iter()
                    .map(|path: &PathBuf| path.display().to_string())
                    .collect::<Vec<_>>();
                return Err(if paths.is_empty() {
                    error
                } else {
                    format!(
                        "{error}; video recovery data retained at {}",
                        paths.join(", ")
                    )
                });
            }
        }
    }
    Ok(retained)
}

pub(crate) fn staging(clips: &Path) -> Result<PathBuf, String> {
    for _ in 0..128 {
        let path = clips.join(format!(
            ".image2x-clip-{}-{}.mp4",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        match OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(_) => return Ok(path),
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("reserve video clip: {error}")),
        }
    }
    Err("unable to reserve video clip".into())
}

/// The cancellation registry covers only the two links and source stat.
pub(crate) fn publish(
    staging: &Path,
    clip: &Path,
    source: &Path,
    stamp: SourceStamp,
    cancel: &Cancellation,
) -> Result<(), String> {
    let identity = proof(clip)?;
    fs::File::open(staging)
        .and_then(|file| file.sync_all())
        .map_err(|e| format!("video clip sync: {e}"))?;
    cancel.run_if_active(|| {
        crate::media::video::real::identity::check_stamp(source, stamp, cancel)?;
        fs::hard_link(staging, &identity).map_err(|e| format!("video clip ownership: {e}"))?;
        fs::hard_link(staging, clip).map_err(|e| format!("video clip publication: {e}"))
    })?;
    fs::File::open(clip.parent().ok_or("video clip parent missing")?)
        .and_then(|dir| dir.sync_all())
        .map_err(|e| format!("video clip sync: {e}"))?;
    fs::remove_file(staging).map_err(|e| format!("video clip staging retained: {e}"))
}

pub(crate) struct Clip<'a> {
    pub job: &'a crate::media::video::real::segment::Job<'a>,
    pub segment: &'a crate::media::video::segment::scale::Segment,
    pub frames: &'a Path,
    pub output: &'a Path,
    pub digits: u32,
    pub video_duration: u32,
    pub options: Vec<String>,
}

pub(crate) fn frame_scale(frames: &Path, width: u32, height: u32) -> Result<u32, String> {
    let mut entries = fs::read_dir(frames)
        .map_err(|e| format!("video frames: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("video frames: {e}"))?;
    entries.sort_by_key(|entry| entry.file_name());
    let first = entries
        .first()
        .ok_or("video segment has no scaled frames")?;
    crate::media::video::real::legacy::frame_scale(&first.path(), width, height)?
        .ok_or_else(|| "video segment frame dimensions do not match the source".into())
}

pub(crate) fn assemble(context: Clip<'_>) -> Result<Option<String>, String> {
    let job = context.job;
    let mut warning = None;
    crate::media::video::real::identity::check_stamp(
        job.source,
        job.source_stamp,
        job.cancellation,
    )?;
    if proven(context.output)? {
        let metadata = crate::media::video::media::run_scoped(
            &crate::media::video::media::VideoMediaRequest::Probe {
                input_path: context
                    .output
                    .to_str()
                    .ok_or("video clip path is not UTF-8")?
                    .into(),
                timeout_ms: job.request.timeout_ms,
            },
            job.deadline,
            job.cancellation,
        );
        match metadata {
            Ok(metadata) => {
                let duration = metadata["duration"]
                    .as_str()
                    .and_then(|s| s.parse::<f64>().ok());
                if metadata["width"].as_u64().unwrap_or(0) > 0
                    && metadata["height"].as_u64().unwrap_or(0) > 0
                    && duration.is_some_and(|seconds| seconds.is_finite() && seconds > 0.0)
                    && proven(context.output)?
                {
                    crate::media::video::real::identity::check_stamp(
                        job.source,
                        job.source_stamp,
                        job.cancellation,
                    )?;
                    job.progress.segment(
                        context.segment.start as u32,
                        context.segment.duration as u32,
                        context.video_duration,
                        true,
                    )?;
                    return Ok(None);
                }
                warning =
                    Some("Existing video clip could not be validated and was retained.".to_owned());
            }
            Err(error)
                if job.cancellation.is_cancelled()
                    || std::time::Instant::now() >= job.deadline
                    || error.contains("cleanup unconfirmed") =>
            {
                return Err(error)
            }
            Err(error) => {
                warning = Some(format!(
                    "Existing video clip was retained after inspection failed: {error}"
                ))
            }
        }
    }
    let retained = retain_unproven(context.output, job.cancellation)?;
    let result = (|| -> Result<(), String> {
        let staging = staging(&context.segment.clips)?;
        let assemble = (|| -> Result<(), String> {
            crate::media::video::media::run_scoped(
                &crate::media::video::media::VideoMediaRequest::AssembleFrames {
                    frame_directory: context
                        .frames
                        .to_str()
                        .ok_or("video frame path is not UTF-8")?
                        .into(),
                    output_path: staging
                        .to_str()
                        .ok_or("video clip path is not UTF-8")?
                        .into(),
                    audio_path: None,
                    denoise_level: None,
                    fps: match &job.request.interpolation {
                        Some(settings) => crate::media::video::real::job::output_fps(
                            job.fps,
                            settings.fps_multiple,
                        )?,
                        None => job.fps.into(),
                    },
                    digits: context.digits,
                    options: context.options,
                    timeout_ms: job.request.timeout_ms,
                },
                job.deadline,
                job.cancellation,
            )?;
            let metadata = crate::media::video::media::run_scoped(
                &crate::media::video::media::VideoMediaRequest::Probe {
                    input_path: staging
                        .to_str()
                        .ok_or("video clip path is not UTF-8")?
                        .into(),
                    timeout_ms: job.request.timeout_ms,
                },
                job.deadline,
                job.cancellation,
            )?;
            if metadata["width"].as_u64().unwrap_or(0) == 0
                || metadata["height"].as_u64().unwrap_or(0) == 0
            {
                return Err("invalid assembled video segment".into());
            }
            publish(
                &staging,
                context.output,
                job.source,
                job.source_stamp,
                job.cancellation,
            )?;
            job.progress.segment(
                context.segment.start as u32,
                context.segment.duration as u32,
                context.video_duration,
                true,
            )?;
            Ok(())
        })();
        assemble.map_err(|error| {
            format!(
                "{error}; inspect video clip staging at {} and output at {}",
                staging.display(),
                context.output.display()
            )
        })
    })();
    let paths = retained
        .iter()
        .map(|path| path.display().to_string())
        .collect::<Vec<_>>();
    if let Err(error) = result {
        return Err(if paths.is_empty() {
            error
        } else {
            format!(
                "{error}; video recovery data retained at {}",
                paths.join(", ")
            )
        });
    }
    if !paths.is_empty() {
        let notice = format!("Video recovery data retained at {}", paths.join(", "));
        warning = Some(match warning {
            Some(previous) => format!("{previous}\n{notice}"),
            None => notice,
        });
    }
    Ok(warning)
}
