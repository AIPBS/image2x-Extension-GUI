// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

pub(crate) fn video_resolution(height: i32, width: i32) -> Result<(i32, i32, bool), &'static str> {
    if height < 0 || width < 0 {
        return Err("Video dimensions must not be negative.");
    }
    let corrected = height % 2 != 0 || width % 2 != 0;
    let height = height
        .checked_add(height % 2)
        .ok_or("Video height is too large.")?;
    let width = width
        .checked_add(width % 2)
        .ok_or("Video width is too large.")?;
    Ok((height, width, corrected))
}

pub(crate) fn scale_resolution(
    original_height: i32,
    original_width: i32,
    dimensions: Option<(i32, i32)>,
    scale: Option<f64>,
    video: bool,
) -> Result<(i32, i32, i32), &'static str> {
    if original_height <= 0 || original_width <= 0 {
        return Err("Original dimensions must be positive.");
    }
    let (height, width) = match (dimensions, scale) {
        (Some((height, width)), None) if height >= 0 && width >= 0 => (height, width),
        (None, Some(scale)) if scale.is_finite() && scale >= 0.0 => {
            let h = scale * f64::from(original_height);
            let w = scale * f64::from(original_width);
            if h > f64::from(i32::MAX) || w > f64::from(i32::MAX) {
                return Err("Scaled dimensions are too large.");
            }
            let (height, width) = (h as i32, w as i32);
            if video {
                let (height, width, _) = video_resolution(height, width)?;
                (height, width)
            } else {
                (height, width)
            }
        }
        _ => return Err("Invalid scale or target dimensions."),
    };
    let ceil_ratio = |target: i32, original: i32| -> i32 {
        target / original + i32::from(target % original != 0)
    };
    let ratio = 1
        .max(ceil_ratio(height, original_height))
        .max(ceil_ratio(width, original_width));
    Ok((height, width, ratio))
}
