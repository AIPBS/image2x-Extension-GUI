//! Non-model image inspection, preparation, resizing and encoding.
mod image_inspect;
mod still_policy;
use std::fs::{self, OpenOptions};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use crate::image::image_media_request::ImageMediaRequest;
use crate::ipc::frame_cancel::Cancellation;
use crate::media::video_media::{canonical_file, output_path, text};
use serde_json::{json, Value};

static NEXT_FILE: AtomicU64 = AtomicU64::new(0);

pub(crate) struct Context<'a> {
    deadline: Instant,
    pub(crate) cancel: &'a Cancellation,
    cwd: PathBuf,
    cleanup_unconfirmed: std::cell::Cell<bool>,
    #[cfg(windows)]
    application_directory: PathBuf,
}
impl Context<'_> {
    pub(crate) fn is_cancelled(&self) -> bool {
        self.cancel.is_cancelled()
    }
    pub(crate) fn encode(
        &mut self,
        input: &Path,
        output: &Path,
        format: &str,
        quality: u32,
        geometry: Option<String>,
    ) -> Result<(), String> {
        if quality > 100 || !format.bytes().all(|b| b.is_ascii_alphanumeric()) || format.is_empty()
        {
            return Err("invalid image format or quality".into());
        }
        let output = output_path(text(output)?.as_str())?;
        let parent = output.parent().ok_or("output directory missing")?;
        let mut temp = None;
        for _ in 0..128 {
            let n = NEXT_FILE.fetch_add(1, Ordering::Relaxed);
            let path = parent.join(format!(".image2x-image-{}-{n}.tmp", std::process::id()));
            match OpenOptions::new().write(true).create_new(true).open(&path) {
                Ok(file) => {
                    drop(file);
                    temp = Some(path);
                    break;
                }
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(e) => return Err(format!("image staging: {e}")),
            }
        }
        let temp = temp.ok_or("unable to create image staging file")?;
        let result = (|| {
            let mut args = vec![format!("{}[0]", text(input)?)];
            if format.eq_ignore_ascii_case("png") && self.inspect(input)?.2 {
                args.extend(["-define".into(), "png:color-type=6".into()]);
            }
            if let Some(size) = geometry {
                args.extend(["-resize".into(), size]);
            }
            args.extend([
                "-quality".into(),
                quality.to_string(),
                format!("{format}:{}", text(&temp)?),
            ]);
            self.command("convert", &args, true)?;
            if fs::metadata(&temp)
                .map_err(|e| format!("image output: {e}"))?
                .len()
                == 0
            {
                return Err("empty image output".into());
            }
            self.cancel.run_if_active(|| {
                if output == input {
                    fs::rename(&temp, &output).map_err(|e| format!("image publication: {e}"))
                } else {
                    crate::image::image_rename::no_replace(&temp, &output)
                        .map_err(|e| format!("image publication: {e}"))
                }
            })
        })();
        if self.cleanup_unconfirmed.get() {
            return Err(format!(
                "{}; image staging retained at {}",
                result
                    .err()
                    .unwrap_or_else(|| "process cleanup unconfirmed".into()),
                temp.display()
            ));
        }
        if let Err(error) = fs::remove_file(&temp) {
            if error.kind() != std::io::ErrorKind::NotFound {
                return Err(format!(
                    "image staging cleanup failed at {}: {error}",
                    temp.display()
                ));
            }
        }
        result
    }
}
pub(crate) fn geometry(width: u32, height: u32, aspect: &str) -> Result<String, String> {
    if width == 0 || height == 0 {
        return Err("invalid resize dimensions".into());
    }
    let suffix = match aspect {
        "ignore" => "!",
        "fit" => "",
        "expand" => "^",
        _ => return Err("invalid aspect ratio mode".into()),
    };
    Ok(format!("{width}x{height}{suffix}"))
}
pub(crate) fn basename(path: &Path) -> Result<&str, String> {
    path.file_stem()
        .and_then(|s| s.to_str())
        .ok_or_else(|| "image filename is invalid".into())
}
pub(crate) fn extension(path: &Path) -> &str {
    path.extension().and_then(|s| s.to_str()).unwrap_or("")
}

pub(crate) fn run(
    id: &str,
    request: ImageMediaRequest,
    application_directory: &Path,
) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    let value = run_in_scope(request, application_directory, &cancel)?;
    if cancel.try_complete()? {
        return Err("image processing cancelled".into());
    }
    Ok(value)
}

/// Runs one media operation under a caller-owned reservation. Publication commits it.
pub(crate) fn run_in_scope(
    request: ImageMediaRequest,
    application_directory: &Path,
    cancel: &Cancellation,
) -> Result<Value, String> {
    #[cfg(not(windows))]
    let _ = application_directory;
    let mut ctx = Context {
        deadline: Instant::now() + Duration::from_secs(3600),
        cancel,
        cwd: std::env::current_dir().map_err(|e| e.to_string())?,
        cleanup_unconfirmed: std::cell::Cell::new(false),
        #[cfg(windows)]
        application_directory: application_directory.to_path_buf(),
    };
    let value = match request {
        ImageMediaRequest::FinishStill { request } => {
            crate::image::image_still::finish(&mut ctx, request)?
        }
        ImageMediaRequest::Inspect { input_path } => {
            let input = canonical_file(&input_path)?;
            let (width, height, alpha) = ctx.inspect(&input)?;
            json!({"width": width, "height": height, "alpha": alpha})
        }
        ImageMediaRequest::CheckAlphaLoss {
            original_path,
            output_path,
        } => {
            let original = canonical_file(&original_path)?;
            let has_alpha = ctx.inspect(&original)?.2;
            let lost = if has_alpha {
                let output = canonical_file(&output_path)?;
                !ctx.inspect(&output)?.2
            } else {
                false
            };
            json!({"alpha_lost": lost})
        }
        ImageMediaRequest::StillAlphaRetry {
            original_path,
            output_path,
            enabled,
            reprocessing,
        } => still_policy::alpha_retry(&ctx, &original_path, &output_path, enabled, reprocessing)?,
        ImageMediaRequest::StillResizePlan {
            input_path,
            requested_scale,
            actual_scale,
            custom,
            width,
            height,
        } => still_policy::resize_plan(
            &ctx,
            &input_path,
            requested_scale,
            actual_scale,
            custom,
            width,
            height,
        )?,
        ImageMediaRequest::Preprocess {
            input_path,
            directory,
            alpha,
            enabled,
        } => {
            let input = canonical_file(&input_path)?;
            let alpha = alpha && ctx.inspect(&input)?.2;
            let ext = extension(&input);
            if !alpha && (!enabled || ext.eq_ignore_ascii_case("png")) {
                json!({"output_path": input_path})
            } else {
                let name = if alpha {
                    format!("{}_W2xEX_PPAC.png", basename(&input)?)
                } else {
                    format!("{}_W2xEX_{}.png", basename(&input)?, ext)
                };
                let parent = match directory {
                    Some(d) => {
                        fs::canonicalize(d).map_err(|e| format!("staging directory: {e}"))?
                    }
                    None => input.parent().ok_or("image parent missing")?.to_path_buf(),
                };
                let output = parent.join(name);
                ctx.encode(&input, &output, "png", 100, None)?;
                json!({"output_path": text(&output)?})
            }
        }
        ImageMediaRequest::Resize {
            input_path,
            output_path,
            width,
            height,
            aspect,
        } => {
            let input = canonical_file(&input_path)?;
            ctx.encode(
                &input,
                Path::new(&output_path),
                "png",
                100,
                Some(geometry(width, height, &aspect)?),
            )?;
            json!({"output_path": output_path})
        }
        ImageMediaRequest::ResizeFolder {
            directory,
            width,
            height,
            aspect,
        } => {
            let size = geometry(width, height, &aspect)?;
            for entry in fs::read_dir(&directory).map_err(|e| format!("frame directory: {e}"))? {
                let path = entry.map_err(|e| e.to_string())?.path();
                if !path.is_file() {
                    continue;
                }
                let input = fs::canonicalize(&path).map_err(|e| e.to_string())?;
                // encode stages the replacement next to the original, so the source remains readable.
                let tmp = input.with_file_name(format!(
                    ".image2x-resized-{}-{}.png",
                    std::process::id(),
                    NEXT_FILE.fetch_add(1, Ordering::Relaxed)
                ));
                ctx.encode(&input, &tmp, "png", 100, Some(size.clone()))?;
                ctx.cancel.run_if_active(|| {
                    fs::rename(&tmp, &input).map_err(|e| format!("frame replacement: {e}"))
                })?;
            }
            json!({})
        }
        ImageMediaRequest::Encode {
            input_path,
            output_path,
            format,
            quality,
        } => {
            let input = canonical_file(&input_path)?;
            ctx.encode(&input, Path::new(&output_path), &format, quality, None)?;
            json!({"output_path": output_path})
        }
        ImageMediaRequest::Save {
            original_path,
            input_path,
            mut format,
            quality,
            auto_alpha,
            scale_label,
            denoise,
        } => {
            let original = canonical_file(&original_path)?;
            let input = canonical_file(&input_path)?;
            if auto_alpha && ctx.inspect(&original)?.2 && (format == "jpg" || format == "tga") {
                format = "png".into();
            }
            if format == extension(&input) && quality == 100 {
                json!({"output_path": input_path})
            } else {
                let suffix = denoise.map(|v| format!("_{v}n")).unwrap_or_default();
                let compressed = if quality < 100 { "_compressed" } else { "" };
                let old_ext = extension(&original);
                let old_suffix = if old_ext != format {
                    format!("_{old_ext}")
                } else {
                    String::new()
                };
                let output = original
                    .parent()
                    .ok_or("image parent missing")?
                    .join(format!(
                        "{}_waifu2x_{}{}{}{}.{}",
                        basename(&original)?,
                        scale_label,
                        suffix,
                        compressed,
                        old_suffix,
                        format
                    ));
                if input == original
                    || output == original
                    || (output.exists()
                        && fs::canonicalize(&output).map_err(|e| e.to_string())? == original)
                {
                    return Err("image conversion would overwrite the original".into());
                }
                ctx.encode(&input, &output, &format, quality, None)?;
                json!({"output_path": text(&output)?})
            }
        }
        ImageMediaRequest::PrepareOutput {
            original_path,
            input_path,
            output_path,
            mut format,
            quality,
            auto_alpha,
            scale_label,
            denoise,
        } => {
            let original = canonical_file(&original_path)?;
            let input = canonical_file(&input_path)?;
            if auto_alpha && (format == "jpg" || format == "tga") && ctx.inspect(&original)?.2 {
                format = "png".into();
            }
            if format == "png" && quality == 100 {
                json!({"input_path": input_path, "output_path": output_path})
            } else {
                let suffix = denoise.map(|v| format!("_{v}n")).unwrap_or_default();
                let compressed = if quality < 100 { "_compressed" } else { "" };
                let old_ext = extension(&original);
                let old_suffix = if old_ext != format {
                    format!("_{old_ext}")
                } else {
                    String::new()
                };
                let output = original
                    .parent()
                    .ok_or("image parent missing")?
                    .join(format!(
                        "{}_waifu2x_{}{}{}{}.{}",
                        basename(&original)?,
                        scale_label,
                        suffix,
                        compressed,
                        old_suffix,
                        format
                    ));
                let converted = input
                    .parent()
                    .ok_or("image parent missing")?
                    .join(format!("converted.{format}"));
                ctx.encode(&input, &converted, &format, quality, None)?;
                json!({"input_path": text(&converted)?, "output_path": text(&output)?})
            }
        }
        ImageMediaRequest::Publish {
            input_path,
            output_path,
            original_path,
        } => {
            let input = canonical_file(&input_path)?;
            let original = canonical_file(&original_path)?;
            let output = crate::media::video_media::output_path(&output_path)?;
            if output == original
                || (output.exists()
                    && fs::canonicalize(&output).map_err(|e| e.to_string())? == original)
            {
                return Err("output is the original image".into());
            }
            crate::image::image_publish::publish(&input, &output, ctx.cancel)?;
            json!({"output_path": text(&output)?})
        }
    };
    if ctx.cancel.is_cancelled() {
        return Err("image processing cancelled".into());
    }
    Ok(value)
}
