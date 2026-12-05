//! GIF sizing and durable completion policy for the whole-job caller.

use std::path::{Path, PathBuf};

use serde_json::{json, Value};

use crate::files::operation::movement::Movement;
use crate::ipc::protocol::{GifFinish, GifRequest};
use crate::media::gif::job::Resize;
use crate::media::gif::media::GifMetadata;

pub(crate) fn plan(
    request: &GifRequest,
    metadata: &GifMetadata,
) -> Result<(u32, Option<Resize>, PathBuf), String> {
    let requested = request.requested_scale.ok_or("GIF scale is missing")?;
    if !requested.is_finite() || requested <= 0.0 || requested > f64::from(u32::MAX) {
        return Err("invalid GIF scale".into());
    }
    let custom_dimensions = match (request.custom_width, request.custom_height) {
        (None, None) => (request.width, request.height),
        (Some(width), Some(height)) => (width, height),
        _ => return Err("invalid GIF output dimensions".into()),
    };
    let custom = match custom_dimensions {
        (0, 0) => None,
        (width, height) if width > 0 && height > 0 => Some((width, height)),
        _ => return Err("invalid GIF output dimensions".into()),
    };
    let fractional = requested.fract() != 0.0;
    let dimensions = if let Some(size) = custom {
        Some(size)
    } else if fractional {
        let dimension = |original: u32| -> Result<u32, String> {
            let scaled = (f64::from(original) * requested).round();
            if scaled < 1.0 || scaled > f64::from(u32::MAX) {
                return Err("invalid GIF output dimensions".into());
            }
            Ok(scaled as u32)
        };
        Some((dimension(metadata.width)?, dimension(metadata.height)?))
    } else {
        None
    };
    let (scale, resize, label) = if let Some((width, height)) = dimensions {
        let aspect = request.aspect.as_deref().unwrap_or(&request.resize_mode);
        let resize = match aspect {
            "ignore" | "exact" => Resize::Exact(width, height),
            "fit" => Resize::Fit(width, height),
            "expand" => Resize::Expand(width, height),
            _ => return Err("invalid GIF resize settings".into()),
        };
        let scale = width
            .div_ceil(metadata.width)
            .max(height.div_ceil(metadata.height))
            .max(1);
        (scale, Some(resize), format!("{width}x{height}"))
    } else {
        (requested as u32, None, format!("{}x", requested as u32))
    };
    let output = if request.output_path.is_empty() {
        let source =
            std::path::absolute(&request.input_path).map_err(|e| format!("GIF source: {e}"))?;
        let filename = source
            .file_name()
            .and_then(|name| name.to_str())
            .ok_or("invalid GIF filename")?;
        let base = filename.rsplit_once('.').map_or("", |(base, _)| base);
        source
            .parent()
            .ok_or("GIF source directory is missing")?
            .join(format!("{base}_waifu2x_{label}_{}n.gif", request.denoise))
    } else {
        PathBuf::from(&request.output_path)
    };
    Ok((scale, resize, output))
}

pub(crate) fn finish(
    id: &str,
    source: &Path,
    output: &Path,
    policy: Option<&GifFinish>,
) -> Result<Value, String> {
    let output = output.to_str().ok_or("GIF output path is not UTF-8")?;
    let Some(policy) = policy else {
        return Ok(json!({"output_path": output}));
    };
    let source = source.to_str().ok_or("GIF source path is not UTF-8")?;
    crate::files::outcome::movement(
        Some(id),
        Movement::FinishImage {
            original: source.to_owned(),
            output: output.to_owned(),
            delete_original: policy.delete_original,
            replace_original: policy.replace_original,
            trash_original: policy.trash_original,
            trash_replaced: policy.trash_replaced,
            output_directory: policy.output_directory.clone(),
            keep_name: policy.keep_name,
            keep_parent: policy.keep_parent,
            overwrite: policy.overwrite,
        },
    )
    .map_err(|e| format!("GIF completion: {e}"))
}
