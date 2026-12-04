//! Non-model image inspection, preparation, resizing and encoding.
use std::fs::{self, OpenOptions};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use crate::frame_cancel::Cancellation;
use crate::image_media_request::ImageMediaRequest;
use crate::video_media::{canonical_file, execute, output_path, text};
use serde_json::{json, Value};

static NEXT_FILE: AtomicU64 = AtomicU64::new(0);

struct Context {
    deadline: Instant,
    cancel: Cancellation,
    cwd: PathBuf,
    #[cfg(windows)]
    application_directory: PathBuf,
}
impl Context {
    fn command(&self, program: &str, args: &[String]) -> Result<String, String> {
        // The supervisor owns and reaps the child and its pipe readers before returning.
        #[cfg(windows)]
        let program = self
            .application_directory
            .join(format!("{program}_waifu2xEX.exe"));
        #[cfg(windows)]
        let program = program
            .to_str()
            .ok_or("media executable path is not UTF-8")?;
        execute(program, args, &self.cwd, self.deadline, &self.cancel)
    }
    fn inspect(&self, input: &Path) -> Result<(u32, u32, bool), String> {
        let args = vec![
            "-format".into(),
            "%w %h %[channels]\\n".into(),
            format!("{}[0]", text(input)?),
        ];
        let output = self.command("identify", &args)?;
        let line = output.lines().next().ok_or("image metadata is empty")?;
        let mut fields = line.split_whitespace();
        let width = fields
            .next()
            .ok_or("missing image width")?
            .parse::<u32>()
            .map_err(|_| "invalid image width")?;
        let height = fields
            .next()
            .ok_or("missing image height")?
            .parse::<u32>()
            .map_err(|_| "invalid image height")?;
        let channels = fields
            .next()
            .ok_or("missing image channels")?
            .to_ascii_lowercase();
        if width == 0 || height == 0 {
            return Err("invalid image dimensions".into());
        }
        Ok((
            width,
            height,
            channels.ends_with('a') || channels.contains("alpha"),
        ))
    }
    fn encode(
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
            self.command("convert", &args)?;
            if fs::metadata(&temp)
                .map_err(|e| format!("image output: {e}"))?
                .len()
                == 0
            {
                return Err("empty image output".into());
            }
            if self.cancel.is_cancelled() {
                return Err("image processing cancelled".into());
            }
            fs::rename(&temp, &output).map_err(|e| format!("image publication: {e}"))?;
            Ok(())
        })();
        if temp.exists() {
            let _ = fs::remove_file(&temp);
        }
        result
    }
}
fn geometry(width: u32, height: u32, aspect: &str) -> Result<String, String> {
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
fn basename(path: &Path) -> Result<&str, String> {
    path.file_stem()
        .and_then(|s| s.to_str())
        .ok_or_else(|| "image filename is invalid".into())
}
fn extension(path: &Path) -> &str {
    path.extension().and_then(|s| s.to_str()).unwrap_or("")
}

pub(crate) fn run(
    id: &str,
    request: ImageMediaRequest,
    application_directory: &Path,
) -> Result<Value, String> {
    #[cfg(not(windows))]
    let _ = application_directory;
    let mut ctx = Context {
        deadline: Instant::now() + Duration::from_secs(3600),
        cancel: Cancellation::register(id)?,
        cwd: std::env::current_dir().map_err(|e| e.to_string())?,
        #[cfg(windows)]
        application_directory: application_directory.to_path_buf(),
    };
    let value = match request {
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
                fs::rename(&tmp, &input).map_err(|e| format!("frame replacement: {e}"))?;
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
                if input != output {
                    fs::remove_file(&input)
                        .map_err(|e| format!("remove converted intermediate: {e}"))?;
                }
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
            if auto_alpha && ctx.inspect(&original)?.2 && (format == "jpg" || format == "tga") {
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
            let output = crate::video_media::output_path(&output_path)?;
            if output == original
                || (output.exists()
                    && fs::canonicalize(&output).map_err(|e| e.to_string())? == original)
            {
                return Err("output is the original image".into());
            }
            if ctx.cancel.complete() {
                return Err("image processing cancelled".into());
            }
            fs::rename(&input, &output).map_err(|e| format!("image publication: {e}"))?;
            json!({"output_path": text(&output)?})
        }
    };
    if ctx.cancel.complete() {
        return Err("image processing cancelled".into());
    }
    Ok(value)
}
