// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Route one still-image force-retry click to the owning job registry.
//!
//! The Qt owner only applies the returned family; the selector-to-registry
//! decision lives here with the rest of the engine identity table.

use crate::engines::still::{retry, srmd};
use crate::runtime::engine_identity::{self, Workload};

/// No registry owns this selector; the owner keeps its deferred signal.
pub(crate) const DEFERRED_FAMILY: &str = "deferred";

pub(crate) fn image(engine_index: i64) -> Result<(&'static str, usize), String> {
    let engine = usize::try_from(engine_index)
        .ok()
        .and_then(|index| engine_identity::select(Workload::Image, index))
        .map(|selector| selector.engine);
    match engine {
        Some("waifu2x-ncnn-vulkan") => retry::force_all().map(|count| ("waifu", count)),
        Some("srmd-ncnn-vulkan" | "srmd-cuda") => {
            srmd::retry::force_all().map(|count| ("srmd", count))
        }
        // The historical Caffe selector reused the SRMD signal; keep that wiring.
        Some("waifu2x-caffe") if engine_index == 4 => {
            srmd::retry::force_all().map(|count| ("srmd", count))
        }
        Some("realsr-ncnn-vulkan" | "realcugan-ncnn-vulkan") => {
            let engine = engine.expect("matched engine selector");
            retry::force_for(engine).map(|count| ("real", count))
        }
        Some("realesrgan-ncnn-vulkan") => {
            retry::force_for("realesrgan-ncnn-vulkan").map(|count| ("realesrgan", count))
        }
        // Anime4K and the Converter accept retries inside their own job.
        Some(engine @ ("anime4k" | "waifu2x-converter")) => {
            retry::force_for(engine).map(|count| (engine, count))
        }
        _ => Ok((DEFERRED_FAMILY, 0)),
    }
}

#[cfg(test)]
mod tests {
    use super::{image, DEFERRED_FAMILY};

    #[test]
    fn every_image_selector_routes_to_one_family() {
        for (index, family) in [
            (0, "waifu"),
            (1, "waifu2x-converter"),
            (2, "srmd"),
            (3, "anime4k"),
            (4, "srmd"),
            (5, "real"),
            (6, "srmd"),
            (7, "realesrgan"),
            (8, "real"),
        ] {
            let (selected, jobs) = image(index).expect("force retry routing");
            assert_eq!(selected, family, "selector {index}");
            assert_eq!(jobs, 0, "no job is active in a unit test");
        }
        for index in [-1, 9, 99] {
            assert_eq!(
                image(index).expect("deferred routing"),
                (DEFERRED_FAMILY, 0)
            );
        }
    }
}
