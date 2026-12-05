//! Still-image output geometry, conversion and transparency policy.
use std::fs;
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

use serde::Deserialize;
use serde_json::{json, Value};

use crate::image::image_media::{basename, extension, geometry, Context};
use crate::media::video_media::{canonical_file, output_path, text};

static NEXT_STAGED: AtomicU64 = AtomicU64::new(0);

#[derive(Clone, Debug, Deserialize)]
pub struct FinishStill {
    pub(crate) original_path: String,
    pub(crate) prepared_path: String,
    pub(crate) output_path: String,
    pub(crate) scale: i32,
    pub(crate) actual_scale: i32,
    pub(crate) custom_width: Option<i32>,
    pub(crate) custom_height: Option<i32>,
    pub(crate) aspect: String,
    pub(crate) format: String,
    pub(crate) quality: u32,
    pub(crate) auto_alpha: bool,
    pub(crate) reprocessing: bool,
    pub(crate) scale_label: String,
    pub(crate) denoise: i32,
    #[serde(skip)]
    pub(crate) work_directory: Option<String>,
    #[serde(skip)]
    pub(crate) final_output_path: Option<String>,
}

fn safe_output(path: &str, original: &Path, prepared: &Path) -> Result<String, String> {
    let output = output_path(path)?;
    if output == original
        || output == prepared
        || (output.exists() && {
            let existing = fs::canonicalize(&output).map_err(|e| e.to_string())?;
            existing == original || existing == prepared
        })
    {
        return Err("image output would overwrite the source".into());
    }
    text(&output)
}

pub(crate) fn finish(ctx: &mut Context<'_>, request: FinishStill) -> Result<Value, String> {
    if request.scale <= 0 || request.actual_scale <= 0 {
        return Err("invalid image scale".into());
    }
    let original = canonical_file(&request.original_path)?;
    let prepared = canonical_file(&request.prepared_path)?;
    let scaled = canonical_file(&request.output_path)?;
    if scaled == original || scaled == prepared {
        return Err("scaled image aliases the source".into());
    }
    let custom = match (request.custom_width, request.custom_height) {
        (Some(w), Some(h)) if w > 0 && h > 0 => Some((w, h)),
        (None, None) => None,
        _ => return Err("invalid custom image resolution".into()),
    };
    match (&request.work_directory, &request.final_output_path) {
        (Some(directory), Some(final_output)) => {
            return finish_staged(
                ctx,
                &request,
                StagedPaths {
                    original: &original,
                    prepared: &prepared,
                    scaled: &scaled,
                    custom,
                    directory,
                    final_output,
                    require_staged_input: true,
                },
            );
        }
        (None, None) => {}
        _ => return Err("incomplete image staging configuration".into()),
    }
    let names = crate::files::file_naming::image_names(
        &request.prepared_path,
        &request.prepared_path,
        request.scale,
        Some(request.denoise),
        custom,
    )
    .map_err(|e| e.to_string())?;
    let final_output = if custom.is_some() {
        names["custom_output"]
            .as_str()
            .ok_or("missing custom output")?
    } else if request.scale != request.actual_scale {
        names["output"].as_str().ok_or("missing image output")?
    } else {
        &request.output_path
    };
    let mut directory = None;
    for _ in 0..128 {
        let n = NEXT_STAGED.fetch_add(1, Ordering::Relaxed);
        let candidate =
            std::env::temp_dir().join(format!(".image2x-finish-{}-{n}", std::process::id()));
        let mut builder = fs::DirBuilder::new();
        #[cfg(unix)]
        {
            use std::os::unix::fs::DirBuilderExt;
            builder.mode(0o700);
        }
        match builder.create(&candidate) {
            Ok(()) => {
                directory = Some(candidate);
                break;
            }
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("image staging: {error}")),
        }
    }
    let directory = directory.ok_or("unable to create image staging directory")?;
    let metadata = fs::symlink_metadata(&directory)
        .map_err(|error| format!("image staging retained at {}: {error}", directory.display()))?;
    let result = finish_staged(
        ctx,
        &request,
        StagedPaths {
            original: &original,
            prepared: &prepared,
            scaled: &scaled,
            custom,
            directory: &text(&directory)?,
            final_output,
            require_staged_input: false,
        },
    );
    // A failed or retrying operation may still have a child using this directory.
    // Keep it rather than deleting files whose lifetime is not confirmed here.
    if let Ok(value) = &result {
        if value["retry_alpha"].as_bool() == Some(false) {
            if let Err(error) = clean_directory(&directory, &metadata) {
                return Ok(
                    json!({"output_path": value["output_path"], "retry_alpha": false,
                    "diagnostic": format!("image staging retained at {}: {error}", directory.display())}),
                );
            }
        }
    }
    result
}

#[cfg(unix)]
fn clean_directory(path: &Path, original: &fs::Metadata) -> std::io::Result<()> {
    use std::os::unix::fs::MetadataExt;
    let current = fs::symlink_metadata(path)?;
    if !current.is_dir() || current.dev() != original.dev() || current.ino() != original.ino() {
        return Err(std::io::Error::other("image staging ownership changed"));
    }
    fs::remove_dir_all(path)
}

#[cfg(not(unix))]
fn clean_directory(_path: &Path, _original: &fs::Metadata) -> std::io::Result<()> {
    Err(std::io::Error::other(
        "image staging ownership is unconfirmed",
    ))
}

struct StagedPaths<'a> {
    original: &'a Path,
    prepared: &'a Path,
    scaled: &'a Path,
    custom: Option<(i32, i32)>,
    directory: &'a str,
    final_output: &'a str,
    require_staged_input: bool,
}

fn finish_staged(
    ctx: &mut Context<'_>,
    request: &FinishStill,
    paths: StagedPaths<'_>,
) -> Result<Value, String> {
    let StagedPaths {
        original,
        prepared,
        scaled,
        custom,
        directory,
        final_output,
        require_staged_input,
    } = paths;
    let directory = fs::canonicalize(directory).map_err(|e| format!("staging directory: {e}"))?;
    if !directory.is_dir() || (require_staged_input && !scaled.starts_with(&directory)) {
        return Err("scaled image is outside the staging directory".into());
    }
    let staged = |extension: &str| {
        directory.join(format!(
            ".image2x-finish-{}-{}.{}",
            std::process::id(),
            NEXT_STAGED.fetch_add(1, Ordering::Relaxed),
            extension
        ))
    };
    let mut result = scaled.to_path_buf();
    if custom.is_some() || request.scale != request.actual_scale {
        let (width, height) = if let Some((w, h)) = custom {
            (w as u32, h as u32)
        } else {
            let (w, h, _) = ctx.inspect(prepared)?;
            (
                w.checked_mul(request.scale as u32)
                    .ok_or("image width is too large")?,
                h.checked_mul(request.scale as u32)
                    .ok_or("image height is too large")?,
            )
        };
        let target = staged("png");
        ctx.encode(
            &result,
            &target,
            "png",
            100,
            Some(geometry(width, height, &request.aspect)?),
        )?;
        result = target;
    }
    let original_alpha = request.auto_alpha && ctx.inspect(original)?.2;
    if !request.reprocessing && original_alpha && !ctx.inspect(&result)?.2 {
        if ctx.is_cancelled() {
            return Err("image processing cancelled".into());
        }
        return Ok(json!({"output_path": text(&result)?, "retry_alpha": true}));
    }
    let mut format = request.format.clone();
    if original_alpha && (format == "jpg" || format == "tga") {
        format = "png".into();
    }
    let output = if format == extension(&result) && request.quality == 100 {
        output_path(final_output)?
    } else {
        if format.is_empty() || !format.bytes().all(|b| b.is_ascii_alphanumeric()) {
            return Err("invalid image format or quality".into());
        }
        let old_ext = extension(original);
        let old_suffix = if old_ext != format {
            format!("_{old_ext}")
        } else {
            String::new()
        };
        let compressed = if request.quality < 100 {
            "_compressed"
        } else {
            ""
        };
        let output = original
            .parent()
            .ok_or("image parent missing")?
            .join(format!(
                "{}_waifu2x_{}_{}n{}{}.{}",
                basename(original)?,
                request.scale_label,
                request.denoise,
                compressed,
                old_suffix,
                format
            ));
        let target = staged(&format);
        ctx.encode(&result, &target, &format, request.quality, None)?;
        result = target;
        output
    };
    if !request.reprocessing && original_alpha && !ctx.inspect(&result)?.2 {
        if ctx.is_cancelled() {
            return Err("image processing cancelled".into());
        }
        return Ok(json!({"output_path": text(&result)?, "retry_alpha": true}));
    }
    let output = output_path(&safe_output(&text(&output)?, original, prepared)?)?;
    // Publication holds the cancellation registry lock through the final no-clobber commit.
    crate::image::image_publish::publish(&result, &output, ctx.cancel)?;
    Ok(json!({"output_path": text(&output)?, "retry_alpha": false}))
}
