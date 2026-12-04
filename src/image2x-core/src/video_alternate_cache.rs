//! Persistent independent segment caches when legacy settings differ.

use std::fs::{self, DirBuilder, OpenOptions};
use std::io::Write;
#[cfg(unix)]
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use crate::video_progress::VideoConfig;
use crate::video_segment_scale::Request;

static NEXT: AtomicU64 = AtomicU64::new(0);

fn text(path: &Path) -> Result<String, String> {
    path.to_str().map(str::to_owned).ok_or_else(|| "video cache path is not UTF-8".into())
}

fn request(original: &Request, root: &Path) -> Result<Request, String> {
    let config = &original.config;
    let clips = root.join("clips");
    Ok(Request {
        config: VideoConfig {
            path: text(&root.join("video.ini"))?,
            scale_ratio: config.scale_ratio, denoise_level: config.denoise_level,
            custom_enabled: config.custom_enabled, custom_height: config.custom_height,
            custom_width: config.custom_width, engine: config.engine.clone(), segmented: true,
            clips_path: text(&clips)?, clips_name: "clips".into(),
            interpolation: config.interpolation, fps_multiple: config.fps_multiple,
        },
        duration: original.duration,
        segment_duration: original.segment_duration,
        split_frames: root.join("frames"),
        scaled_frames: root.join("frames").join("scaled"),
    })
}

fn reusable(root: &Path, original: &Request) -> Result<bool, String> {
    let selected = request(original, root)?;
    let checkpoint = Path::new(&selected.config.path);
    match fs::symlink_metadata(checkpoint) {
        Ok(metadata) if metadata.file_type().is_file() => {}
        Ok(_) => return Ok(false),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
            let mut entries = fs::read_dir(root).map_err(|e| format!("video cache: {e}"))?;
            return Ok(entries.all(|entry| entry.is_ok_and(|entry| entry.file_name() == "identity.json")));
        }
        Err(error) => return Err(format!("video checkpoint: {error}")),
    }
    let bytes = fs::read(checkpoint).map_err(|e| format!("video checkpoint: {e}"))?;
    let map = match crate::qt_ini::parse(&bytes, true) {
        Ok(map) => map,
        Err(_) => return Ok(false),
    };
    if !crate::video_segment_config::matches(&map, &selected.config).unwrap_or(false)
        || crate::video_segment_config::clips(&map).ok() != Some(selected.config.clips_path.as_str())
    {
        return Ok(false);
    }
    let state = match crate::video_orchestration::next(&crate::video_orchestration::SegmentRequest {
        path: selected.config.path, duration: selected.duration, segment_duration: selected.segment_duration,
    }) {
        Ok(state) => state,
        Err(error) if error.starts_with("video checkpoint read:") => return Err(error),
        Err(_) => return Ok(false),
    };
    let last = state["last_clip"].as_i64().ok_or("invalid video checkpoint clip")?;
    for number in 0..=last {
        let clip = root.join("clips").join(format!("{number}.mp4"));
        match fs::symlink_metadata(clip) {
            Ok(metadata) if metadata.file_type().is_file() && metadata.len() > 0 => {}
            Ok(_) => return Ok(false),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(false),
            Err(error) => return Err(format!("video checkpoint clip: {error}")),
        }
    }
    Ok(true)
}

/// Select or exclusively reserve a persistent private cache. The identity must
/// cover the source and every selected setting absent from the legacy INI.
pub(crate) fn select(original: &Request, identity: &str, retained: &mut Vec<PathBuf>) -> Result<Request, String> {
    if identity.is_empty() { return Err("independent video cache identity is empty".into()); }
    let old = Path::new(&original.config.path);
    let parent = old.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."));
    let parent = fs::canonicalize(parent).map_err(|e| format!("video cache directory: {e}"))?;
    let old_path = parent.join(old.file_name().ok_or("video checkpoint filename is missing")?);
    let filename = old.file_name().and_then(|s| s.to_str()).ok_or("video checkpoint filename is not UTF-8")?;
    let prefix = format!(".{filename}.image2x-video-");
    let config = &original.config;
    let marker = serde_json::to_vec(&serde_json::json!({
        "checkpoint": text(&old_path)?, "identity": identity, "engine": config.engine,
        "scale": config.scale_ratio, "denoise": config.denoise_level,
        "custom": config.custom_enabled, "width": config.custom_width, "height": config.custom_height,
        "interpolation": config.interpolation, "fps_multiple": config.fps_multiple,
        "duration": original.duration,
    })).map_err(|e| format!("video cache identity: {e}"))?;
    let mut candidates = Vec::new();
    for entry in fs::read_dir(&parent).map_err(|e| format!("video cache search: {e}"))? {
        let entry = entry.map_err(|e| format!("video cache search: {e}"))?;
        if !entry.file_name().to_string_lossy().starts_with(&prefix)
            || !entry.file_type().map_err(|e| format!("video cache search: {e}"))?.is_dir()
        { continue; }
        let root = entry.path();
        match fs::symlink_metadata(root.join(".image2x-untrusted")) {
            Ok(_) => { retained.push(root); continue; }
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
            Err(error) => return Err(format!("video cache trust marker: {error}")),
        }
        let marker_path = root.join("identity.json");
        let metadata = match fs::symlink_metadata(&marker_path) {
            Ok(metadata) if metadata.is_file() => metadata,
            Ok(_) => { retained.push(root); continue; }
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => { retained.push(root); continue; }
            Err(error) => return Err(format!("video cache identity: {error}")),
        };
        if metadata.len() == marker.len() as u64
            && fs::read(&marker_path).map_err(|e| format!("video cache identity: {e}"))? == marker
            && reusable(&root, original)?
        {
            candidates.push(root);
        } else {
            retained.push(root);
        }
    }
    candidates.sort();
    if let Some(root) = candidates.into_iter().next() { return request(original, &root); }
    for _ in 0..128 {
        let root = parent.join(format!("{prefix}{}-{}", std::process::id(), NEXT.fetch_add(1, Ordering::Relaxed)));
        let mut builder = DirBuilder::new();
        #[cfg(unix)]
        builder.mode(0o700);
        match builder.create(&root) {
            Ok(()) => {
                let result = (|| {
                    let mut file = OpenOptions::new().write(true).create_new(true).open(root.join("identity.json"))
                        .map_err(|e| format!("video cache identity: {e}"))?;
                    file.write_all(&marker).map_err(|e| format!("video cache identity: {e}"))?;
                    file.flush().map_err(|e| format!("video cache identity: {e}"))?;
                    request(original, &root)
                })();
                return result.map_err(|error| format!("{error}; cache retained at {}", root.display()));
            }
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("reserve independent video cache: {error}")),
        }
    }
    Err("unable to reserve independent video cache".into())
}
