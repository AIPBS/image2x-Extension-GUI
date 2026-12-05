//! Still-image resize and transparency retry decisions.

use super::{canonical_file, Context};
use serde_json::{json, Value};

pub(super) fn alpha_retry(
    ctx: &Context,
    original_path: &str,
    output_path: &str,
    enabled: bool,
    reprocessing: bool,
) -> Result<Value, String> {
    let retry = if enabled && !reprocessing {
        let original = canonical_file(original_path)?;
        if ctx.inspect(&original)?.2 {
            let output = canonical_file(output_path)?;
            !ctx.inspect(&output)?.2
        } else {
            false
        }
    } else {
        false
    };
    Ok(json!({"retry": retry}))
}

pub(super) fn resize_plan(
    ctx: &Context,
    input_path: &str,
    requested_scale: i32,
    actual_scale: i32,
    custom: bool,
    width: i32,
    height: i32,
) -> Result<Value, String> {
    let resize = custom || requested_scale != actual_scale;
    let (width, height) = if resize && !custom {
        let input = canonical_file(input_path)?;
        let (width, height, _) = ctx.inspect(&input)?;
        let width = i32::try_from(width).map_err(|_| "image width is too large")?;
        let height = i32::try_from(height).map_err(|_| "image height is too large")?;
        let (height, width, _) = crate::image::resolution::scale_resolution(
            height,
            width,
            None,
            Some(f64::from(requested_scale)),
            false,
        )?;
        (width, height)
    } else {
        (width, height)
    };
    Ok(json!({"resize": resize, "width": width, "height": height}))
}
