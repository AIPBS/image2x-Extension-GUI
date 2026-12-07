// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Deserialize)]
#[serde(untagged)]
enum AspectChoice {
    Previous(String),
    Index(i64),
}

pub(crate) fn aspect<'de, D>(deserializer: D) -> Result<String, D::Error>
where
    D: serde::Deserializer<'de>,
{
    Ok(match AspectChoice::deserialize(deserializer)? {
        AspectChoice::Previous(value) => value,
        AspectChoice::Index(0) => "ignore".into(),
        AspectChoice::Index(1) => "fit".into(),
        AspectChoice::Index(_) => "expand".into(),
    })
}

#[derive(Debug, Deserialize)]
pub struct Selection {
    pub apply_all: bool,
    #[serde(default = "allow_all_by_default")]
    pub allow_apply_all: bool,
    pub counts: [usize; 3],
    pub selected: [i32; 3],
    pub cancel: bool,
    pub height: i32,
    pub width: i32,
}

fn allow_all_by_default() -> bool {
    true
}

pub(crate) fn selection(request: Selection) -> Result<Value, &'static str> {
    if request.height < 0 || request.width < 0 {
        return Err("Dimensions must not be negative.");
    }
    let mut targets = Vec::new();
    let apply_all = request.apply_all && request.allow_apply_all;
    if apply_all {
        for (kind, count) in request.counts.into_iter().enumerate() {
            for row in 0..count {
                targets.push((kind, row));
            }
        }
        if targets.is_empty() {
            return Err("No items are in the list.");
        }
    } else {
        for (kind, row) in request.selected.into_iter().enumerate() {
            if row >= 0 {
                let row = row as usize;
                if row >= request.counts[kind] {
                    return Err("Selected item is no longer available.");
                }
                targets.push((kind, row));
                break;
            }
        }
        if targets.is_empty() {
            return Err("No items are currently selected.");
        }
    }
    let has_video = targets.iter().any(|(kind, _)| *kind == 2);
    let (video_height, video_width, corrected) = if has_video && !request.cancel {
        video_resolution(request.height, request.width)?
    } else {
        (request.height, request.width, false)
    };
    let actions: Vec<Value> = targets
        .into_iter()
        .map(|(kind, row)| {
            let (height, width) = if kind == 2 {
                (video_height, video_width)
            } else {
                (request.height, request.width)
            };
            json!({"kind": kind, "row": row, "height": height, "width": width})
        })
        .collect();
    Ok(
        json!({"actions": actions, "cancel": request.cancel, "corrected": corrected, "apply_all": apply_all}),
    )
}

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
