//! Assemble sequential video clips using FFmpeg's concat demuxer.

use std::fs;
use std::io::Write;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::media::{canonical_file, execute, output_path, text};

static NEXT_LIST: AtomicU64 = AtomicU64::new(0);

pub(crate) fn assemble(
    clips: &[String],
    output: &str,
    audio: Option<&str>,
    options: &[String],
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    if clips.is_empty() {
        return Err("no video clips to assemble".into());
    }
    let output = output_path(output)?;
    let cwd = output.parent().ok_or("output directory is missing")?;
    let mut lines = String::new();
    for clip in clips {
        let clip = canonical_file(clip)?;
        if clip == output {
            return Err("output must differ from clips".into());
        }
        let path = text(&clip)?;
        if path.contains(['\n', '\r']) {
            return Err("clip path contains a newline".into());
        }
        lines.push_str(&format!("file '{}'\n", path.replace('\'', "'\\''")));
    }
    let mut list = None;
    for _ in 0..128 {
        let sequence = NEXT_LIST.fetch_add(1, Ordering::Relaxed);
        let path = std::env::temp_dir().join(format!(
            "image2x-video-{}-{sequence}.txt",
            std::process::id()
        ));
        match fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&path)
        {
            Ok(file) => {
                list = Some((path, file));
                break;
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("clip list: {e}")),
        }
    }
    let (path, mut file) = list.ok_or("unable to create clip list")?;
    let result = (|| -> Result<(), String> {
        file.write_all(lines.as_bytes())
            .map_err(|e| format!("clip list: {e}"))?;
        file.flush().map_err(|e| format!("clip list: {e}"))?;
        let mut args = vec![
            "-v".into(),
            "error".into(),
            "-nostdin".into(),
            "-y".into(),
            "-f".into(),
            "concat".into(),
            "-safe".into(),
            "0".into(),
            "-i".into(),
            text(&path)?,
        ];
        if let Some(audio) = audio {
            let audio = canonical_file(audio)?;
            if audio == output {
                return Err("output must differ from audio".into());
            }
            args.extend(["-i".into(), text(&audio)?]);
        }
        args.extend(options.iter().cloned());
        args.push(text(&output)?);
        execute("ffmpeg", &args, cwd, deadline, cancel)?;
        Ok(())
    })();
    drop(file);
    let cleanup = fs::remove_file(&path);
    result?;
    cleanup.map_err(|e| format!("clip list cleanup: {e}"))?;
    Ok(())
}
