// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Engine identity for each workload selector index.
//!
//! The UI selector indexes below are the only mapping from a combo-box index to
//! an engine, its model selector, its runtime directory and its executable. The
//! model is the model selector the UI sends to a job, which can differ from the
//! model directory names in the runtime table.

use std::path::{Path, PathBuf};

use serde::Serialize;
use serde_json::Value;

use super::{
    definition, runtime_root, ANIME4K, CAIN_NCNN_VULKAN, DAIN_NCNN_VULKAN, IFRNET_NCNN_VULKAN,
    REALCUGAN_NCNN_VULKAN, REALESRGAN_NCNN_VULKAN, REALSR_NCNN_VULKAN, RIFE_NCNN_VULKAN, SRMD_CUDA,
    SRMD_NCNN_VULKAN, WAIFU2X_CAFFE, WAIFU2X_CONVERTER, WAIFU2X_NCNN_VULKAN,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Workload {
    Image,
    Gif,
    Video,
    FrameInterpolation,
}

pub struct Selector {
    pub engine: &'static str,
    pub model: &'static str,
}

/// Still-image and animation selectors share one order, matching both combo boxes.
const STILL_SELECTORS: &[Selector] = &[
    Selector {
        engine: WAIFU2X_NCNN_VULKAN,
        model: "waifu2x-upconv-anime",
    },
    Selector {
        engine: WAIFU2X_CONVERTER,
        model: "models_rgb",
    },
    Selector {
        engine: SRMD_NCNN_VULKAN,
        model: "srmd",
    },
    Selector {
        engine: ANIME4K,
        model: "anime4k",
    },
    Selector {
        engine: WAIFU2X_CAFFE,
        model: "anime_style_art",
    },
    Selector {
        engine: REALSR_NCNN_VULKAN,
        model: "realsr-df2k-jpeg",
    },
    Selector {
        engine: SRMD_CUDA,
        model: "srmd-cuda",
    },
    Selector {
        engine: REALESRGAN_NCNN_VULKAN,
        model: "realesr-animevideov3-x2",
    },
    Selector {
        engine: REALCUGAN_NCNN_VULKAN,
        model: "models-se",
    },
];

/// The video combo box lists Anime4K before SRMD; the still selectors do not.
const VIDEO_SELECTORS: &[Selector] = &[
    Selector {
        engine: WAIFU2X_NCNN_VULKAN,
        model: "waifu2x-upconv-anime",
    },
    Selector {
        engine: WAIFU2X_CONVERTER,
        model: "models_rgb",
    },
    Selector {
        engine: ANIME4K,
        model: "anime4k",
    },
    Selector {
        engine: SRMD_NCNN_VULKAN,
        model: "srmd",
    },
    Selector {
        engine: WAIFU2X_CAFFE,
        model: "anime_style_art",
    },
    Selector {
        engine: REALSR_NCNN_VULKAN,
        model: "realsr-df2k-jpeg",
    },
    Selector {
        engine: SRMD_CUDA,
        model: "srmd-cuda",
    },
    Selector {
        engine: REALESRGAN_NCNN_VULKAN,
        model: "realesr-animevideov3-x2",
    },
    Selector {
        engine: REALCUGAN_NCNN_VULKAN,
        model: "models-se",
    },
];

const FRAME_INTERPOLATION_SELECTORS: &[Selector] = &[
    Selector {
        engine: RIFE_NCNN_VULKAN,
        model: "rife-v4.6",
    },
    Selector {
        engine: CAIN_NCNN_VULKAN,
        model: "cain",
    },
    Selector {
        engine: DAIN_NCNN_VULKAN,
        model: "best",
    },
    Selector {
        engine: IFRNET_NCNN_VULKAN,
        model: "IFRNet_Vimeo90K",
    },
];

#[derive(Serialize)]
pub struct Listing {
    pub workload: &'static str,
    pub engines: Vec<&'static str>,
}

#[derive(Serialize)]
pub struct Identity {
    pub workload: &'static str,
    pub index: usize,
    pub engine: &'static str,
    pub model: &'static str,
    pub directory: PathBuf,
    pub executable: PathBuf,
}

impl Workload {
    pub fn parse(name: &str) -> Option<Self> {
        match name {
            "image" => Some(Self::Image),
            "gif" => Some(Self::Gif),
            "video" => Some(Self::Video),
            "frame_interpolation" => Some(Self::FrameInterpolation),
            _ => None,
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::Image => "image",
            Self::Gif => "gif",
            Self::Video => "video",
            Self::FrameInterpolation => "frame_interpolation",
        }
    }

    pub fn selectors(self) -> &'static [Selector] {
        match self {
            Self::Image | Self::Gif => STILL_SELECTORS,
            Self::Video => VIDEO_SELECTORS,
            Self::FrameInterpolation => FRAME_INTERPOLATION_SELECTORS,
        }
    }
}

pub fn select(workload: Workload, index: usize) -> Option<&'static Selector> {
    workload.selectors().get(index)
}

pub fn selector_index(workload: Workload, engine: &str) -> Option<usize> {
    workload
        .selectors()
        .iter()
        .position(|selector| selector.engine == engine)
}

pub fn engines(workload: Workload) -> Vec<&'static str> {
    workload
        .selectors()
        .iter()
        .map(|selector| selector.engine)
        .collect()
}

/// Resolve one identity, the reverse mapping, or the selectable engine list.
pub fn resolve(
    application: &Path,
    workload: &str,
    index: Option<usize>,
    engine: Option<&str>,
) -> Result<Value, String> {
    let workload =
        Workload::parse(workload).ok_or_else(|| format!("unknown engine workload: {workload}"))?;
    let selected = match (index, engine) {
        (None, None) => {
            return serde_json::to_value(Listing {
                workload: workload.name(),
                engines: engines(workload),
            })
            .map_err(|error| error.to_string());
        }
        (Some(index), None) => match select(workload, index) {
            Some(selector) => (index, selector),
            None => {
                return Err(format!(
                    "unknown {} selector index: {index}",
                    workload.name()
                ))
            }
        },
        (None, Some(engine)) => match selector_index(workload, engine) {
            Some(index) => (index, &workload.selectors()[index]),
            None => {
                return Err(format!(
                    "unknown {} engine selector: {engine}",
                    workload.name()
                ))
            }
        },
        (Some(_), Some(_)) => {
            return Err("provide exactly one engine selector index or engine".to_owned())
        }
    };
    let (index, selector) = selected;
    let runtime = definition(selector.engine)
        .ok_or_else(|| format!("runtime definition is missing for {}", selector.engine))?;
    let directory = runtime_root(application).join(selector.engine);
    let executable = directory.join(runtime.executable);
    serde_json::to_value(Identity {
        workload: workload.name(),
        index,
        engine: selector.engine,
        model: selector.model,
        directory,
        executable,
    })
    .map_err(|error| error.to_string())
}

#[cfg(test)]
mod tests {
    use super::{engines, resolve, select, selector_index, Workload};
    use crate::runtime::{definition, runtime_root};
    use std::path::Path;

    const APPLICATION: &str = "/opt/image2x";

    const WORKLOADS: [Workload; 4] = [
        Workload::Image,
        Workload::Gif,
        Workload::Video,
        Workload::FrameInterpolation,
    ];

    fn identity(workload: Workload, index: usize) -> serde_json::Value {
        resolve(Path::new(APPLICATION), workload.name(), Some(index), None)
            .expect("selector index should resolve")
    }

    #[test]
    fn every_selector_index_resolves() {
        for workload in WORKLOADS {
            for (index, selector) in workload.selectors().iter().enumerate() {
                let value = identity(workload, index);
                assert_eq!(value["workload"], workload.name());
                assert_eq!(value["index"], serde_json::json!(index));
                assert_eq!(value["engine"], selector.engine);
                assert_eq!(value["model"], selector.model);
                let runtime = definition(selector.engine)
                    .expect("every selector engine has a runtime definition");
                let directory = runtime_root(Path::new(APPLICATION)).join(selector.engine);
                assert_eq!(value["directory"], directory.to_string_lossy().as_ref());
                assert_eq!(
                    value["executable"],
                    directory
                        .join(runtime.executable)
                        .to_string_lossy()
                        .as_ref()
                );
            }
        }
    }

    #[test]
    fn reverse_mapping_returns_the_same_selector() {
        for workload in WORKLOADS {
            for (index, selector) in workload.selectors().iter().enumerate() {
                assert_eq!(selector_index(workload, selector.engine), Some(index));
                assert_eq!(
                    select(workload, index).map(|found| found.engine),
                    Some(selector.engine)
                );
                let reversed = resolve(
                    Path::new(APPLICATION),
                    workload.name(),
                    None,
                    Some(selector.engine),
                )
                .expect("engine selector should resolve");
                assert_eq!(reversed["index"], serde_json::json!(index));
                assert_eq!(reversed["model"], selector.model);
                assert_eq!(reversed, identity(workload, index));
            }
        }
    }

    #[test]
    fn selectable_engine_list_matches_the_table() {
        for workload in WORKLOADS {
            let listed = engines(workload);
            assert!(!listed.is_empty());
            let value = resolve(Path::new(APPLICATION), workload.name(), None, None)
                .expect("engine list should resolve");
            assert_eq!(value["workload"], workload.name());
            assert_eq!(value["engines"], serde_json::json!(listed));
            assert!(value.get("engine").is_none());
        }
    }

    #[test]
    fn invalid_selector_is_rejected() {
        for workload in WORKLOADS {
            let count = workload.selectors().len();
            for index in [count, count + 1, usize::MAX] {
                assert!(
                    resolve(Path::new(APPLICATION), workload.name(), Some(index), None).is_err(),
                    "{} index {index} must be rejected",
                    workload.name()
                );
            }
        }
    }

    #[test]
    fn unknown_workload_and_engine_are_rejected() {
        assert!(resolve(Path::new(APPLICATION), "audio", Some(0), None).is_err());
        assert!(resolve(Path::new(APPLICATION), "video", None, Some("anime4k-cuda")).is_err());
        assert!(resolve(Path::new(APPLICATION), "video", Some(0), Some("anime4k")).is_err());
    }
}
