// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Request planning for the video paths.
//!
//! The UI sends the raw widget values. Every mapping decision lives here:
//! engine kind, model and device selection, retries, audio flags, bitrate,
//! resolution and segment handling. A refusal is a code the UI turns back into
//! its own translated message.

pub(crate) mod completion;
pub(crate) mod interpolation;
pub(crate) mod real;
pub(crate) mod upscale;

use serde::Deserialize;
use serde_json::Value;

#[derive(Deserialize)]
#[serde(untagged)]
enum StyleChoice {
    Previous(bool),
    Index(i64),
}

fn style_2d<'de, D>(deserializer: D) -> Result<bool, D::Error>
where
    D: serde::Deserializer<'de>,
{
    Ok(match StyleChoice::deserialize(deserializer)? {
        StyleChoice::Previous(value) => value,
        StyleChoice::Index(index) => index == 0,
    })
}

/// A refused selection. The UI owns the translated text for each code.
pub(crate) type Rejection = &'static str;

/// The frame-interpolation widgets of a whole-video job. The core decides
/// whether the job interpolates and maps the settings it would run.
#[derive(Debug, Deserialize)]
pub struct InterpolationInput {
    pub enabled: bool,
    #[serde(default)]
    pub values: Value,
    #[serde(default)]
    pub queue_row: usize,
}

impl InterpolationInput {
    /// The settings to interpolate with, or `None` when the job does not.
    pub(crate) fn settings(&self) -> Result<Option<Value>, Rejection> {
        if !self.enabled {
            return Ok(None);
        }
        let values: interpolation::InterpolationPlan =
            serde_json::from_value(self.values.clone()).map_err(|_| "interpolation")?;
        Ok(Some(interpolation::plan(&values)))
    }
}
mod command_words;
