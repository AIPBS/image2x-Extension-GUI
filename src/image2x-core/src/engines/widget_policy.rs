// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Widget ranges, defaults and enablement for every engine selector.
//!
//! The Qt owner applies these values as data; it keeps no engine switch of its
//! own. Tooltips travel as codes because their text stays translatable in Qt.

use std::collections::BTreeMap;

use serde::Serialize;
use serde_json::{json, Value};

const NO_REDUCTION: &str = "range_no_reduction";
const RANGE: &str = "range";
const AUTO: &str = "auto";
const LOCKED: &str = "locked";
/// The shared denoise widget only reports that the Real-CUGAN widget owns the level.
const REALCUGAN_DENOISE: &str = "realcugan";
/// The engine selector that shows the waifu2x style and Caffe model choices.
const WAIFU2X_INDEX: i64 = 0;
const CAFFE_INDEX: i64 = 4;
const SRMD_NCNN_VULKAN: &str = "srmd-ncnn-vulkan";
const SRMD_CUDA: &str = "srmd-cuda";
const WAIFU2X_CAFFE: &str = "waifu2x-caffe";

/// Which controls an engine honours. The still-image SRMD slot is shared by
/// three engines, so the Qt owner asks here instead of comparing engine names.
#[derive(Clone, Debug, PartialEq, Serialize)]
struct Capability {
    /// The engine applies TTA at all.
    tta: bool,
    /// The engine honours the shared device/GPU selection.
    device: bool,
    /// The engine honours the shared tile size.
    tile: bool,
    /// A job asks for a device per pass, so the owner polls for one.
    per_pass_devices: bool,
    /// The engine reads the waifu2x-caffe settings instead of the shared ones.
    caffe_settings: bool,
}

/// The engines that share the still-image slot's controls. Every other engine
/// owns distinct widgets and a distinct worker, so the owner masks nothing.
fn still_capabilities() -> BTreeMap<&'static str, Capability> {
    BTreeMap::from([
        (
            SRMD_NCNN_VULKAN,
            Capability {
                tta: true,
                device: true,
                tile: true,
                per_pass_devices: true,
                caffe_settings: false,
            },
        ),
        (
            SRMD_CUDA,
            Capability {
                tta: false,
                device: false,
                tile: false,
                per_pass_devices: false,
                caffe_settings: false,
            },
        ),
        (
            WAIFU2X_CAFFE,
            Capability {
                tta: true,
                device: false,
                tile: false,
                per_pass_devices: false,
                caffe_settings: true,
            },
        ),
    ])
}

#[derive(Clone, Debug, PartialEq, Serialize)]
pub struct Values {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub range: Option<(i64, i64)>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub value: Option<i64>,
    pub enabled: bool,
    pub tooltip: &'static str,
}

/// One engine's denoise values, with the Anime4K mode variant when it has one.
#[derive(Clone, Debug, PartialEq, Serialize)]
pub struct EnginePolicy {
    pub default: Values,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub acnet_hdn: Option<Values>,
}

fn values(range: (i64, i64), value: i64, enabled: bool, tooltip: &'static str) -> Values {
    Values {
        range: Some(range),
        value: Some(value),
        enabled,
        tooltip,
    }
}

fn plain(range: (i64, i64), default: i64, enabled: bool) -> EnginePolicy {
    EnginePolicy {
        default: values(range, default, enabled, NO_REDUCTION),
        acnet_hdn: None,
    }
}

/// Anime4K exposes denoise only while ACNet and HDN are both on.
fn anime4k() -> EnginePolicy {
    EnginePolicy {
        default: values((-1, 0), -1, false, LOCKED),
        acnet_hdn: Some(values((1, 3), 1, true, RANGE)),
    }
}

fn still_denoise() -> BTreeMap<i64, EnginePolicy> {
    BTreeMap::from([
        (0, plain((-1, 3), 2, true)),
        (1, plain((0, 3), 2, true)),
        (2, plain((-1, 10), 4, true)),
        (3, anime4k()),
        (4, plain((-1, 3), 2, true)),
        (
            5,
            EnginePolicy {
                default: values((0, 1), 1, false, AUTO),
                acnet_hdn: None,
            },
        ),
        (6, plain((-1, 10), 4, true)),
    ])
}

fn video_denoise() -> BTreeMap<i64, EnginePolicy> {
    let mut rows = BTreeMap::from([
        (0, plain((-1, 3), 2, true)),
        (1, plain((0, 3), 2, true)),
        (2, anime4k()),
        (3, plain((-1, 10), 4, true)),
        (4, plain((-1, 3), 2, true)),
        (
            5,
            EnginePolicy {
                default: values((0, 1), 1, false, AUTO),
                acnet_hdn: None,
            },
        ),
        (6, plain((-1, 10), 4, true)),
        (7, plain((-1, 3), 2, true)),
    ]);
    // The Real-CUGAN denoise widget owns this level; the shared one keeps its
    // current range and only reports where the level comes from.
    rows.insert(
        8,
        EnginePolicy {
            default: Values {
                range: None,
                value: None,
                enabled: false,
                tooltip: REALCUGAN_DENOISE,
            },
            acnet_hdn: None,
        },
    );
    rows
}

/// The whole widget policy table, sent once and cached by the Qt owner.
pub fn table() -> Value {
    let still = still_denoise();
    json!({
        "denoise": {
            "image": still,
            "gif": still_denoise(),
            "video": video_denoise(),
        },
        "waifu2x_variant": {
            "0": {
                "style_enabled": true,
                "style_visible": true,
                "requires_any_engine_index": WAIFU2X_INDEX,
            },
            "1": {"style_enabled": false, "style_visible": false},
        },
        "image_style": {
            "0": {"model_enabled": true},
            "1": {"model_enabled": false},
        },
        "caffe_style": {"engine_index": CAFFE_INDEX, "visible": true, "enabled": true},
        "realcugan_denoise": {
            "0": {"allowed": [0, 1, 2, 3]},
            "1": {"allowed": [0, 3]},
            "2": {"allowed": [0]},
        },
        // Only the workloads whose owner masks controls appear here.
        "capabilities": {
            "image": still_capabilities(),
        },
    })
}

#[cfg(test)]
mod tests {
    use super::table;
    use serde_json::{json, Value};

    fn engine(workload: &str, index: i64) -> Value {
        table()["denoise"][workload]
            .get(index.to_string())
            .cloned()
            .unwrap_or(Value::Null)
    }

    #[test]
    fn still_selectors_keep_the_old_denoise_ranges() {
        let expected = [
            json!({"default": {"range": [-1, 3], "value": 2, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [0, 3], "value": 2, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [-1, 10], "value": 4, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [-1, 0], "value": -1, "enabled": false,
                               "tooltip": "locked"},
                   "acnet_hdn": {"range": [1, 3], "value": 1, "enabled": true,
                                 "tooltip": "range"}}),
            json!({"default": {"range": [-1, 3], "value": 2, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [0, 1], "value": 1, "enabled": false,
                               "tooltip": "auto"}}),
            json!({"default": {"range": [-1, 10], "value": 4, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
        ];
        for workload in ["image", "gif"] {
            for (index, row) in expected.iter().enumerate() {
                assert_eq!(&engine(workload, index as i64), row, "{workload} {index}");
            }
            // The still combo stops before the added video-only engines.
            assert!(engine(workload, 7).is_null());
            assert!(engine(workload, 8).is_null());
        }
    }

    #[test]
    fn video_selectors_keep_the_old_denoise_ranges() {
        let expected = [
            json!({"default": {"range": [-1, 3], "value": 2, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [0, 3], "value": 2, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [-1, 0], "value": -1, "enabled": false,
                               "tooltip": "locked"},
                   "acnet_hdn": {"range": [1, 3], "value": 1, "enabled": true,
                                 "tooltip": "range"}}),
            json!({"default": {"range": [-1, 10], "value": 4, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [-1, 3], "value": 2, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [0, 1], "value": 1, "enabled": false,
                               "tooltip": "auto"}}),
            json!({"default": {"range": [-1, 10], "value": 4, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"range": [-1, 3], "value": 2, "enabled": true,
                               "tooltip": "range_no_reduction"}}),
            json!({"default": {"enabled": false, "tooltip": "realcugan"}}),
        ];
        for (index, row) in expected.iter().enumerate() {
            assert_eq!(&engine("video", index as i64), row, "video {index}");
        }
        assert!(engine("video", 9).is_null());
    }

    #[test]
    fn anime4k_is_the_only_mode_variant() {
        for (workload, index) in [("image", 3), ("gif", 3), ("video", 2)] {
            let row = engine(workload, index);
            assert_eq!(row["acnet_hdn"]["range"], json!([1, 3]), "{workload}");
            assert_eq!(row["default"]["enabled"], json!(false), "{workload}");
        }
        let table = table();
        let mut variant_rows = Vec::new();
        for workload in ["image", "gif", "video"] {
            for (index, row) in table["denoise"][workload].as_object().expect("engine rows") {
                if row.get("acnet_hdn").is_some() {
                    variant_rows.push(format!("{workload}:{index}"));
                }
            }
        }
        assert_eq!(variant_rows, vec!["image:3", "gif:3", "video:2"]);
    }

    #[test]
    fn model_variant_tables_match_the_widget_wiring() {
        let table = table();
        assert_eq!(
            table["waifu2x_variant"],
            json!({
                "0": {"style_enabled": true, "style_visible": true,
                      "requires_any_engine_index": 0},
                "1": {"style_enabled": false, "style_visible": false},
            })
        );
        assert_eq!(
            table["image_style"],
            json!({
                "0": {"model_enabled": true},
                "1": {"model_enabled": false},
            })
        );
        assert_eq!(
            table["caffe_style"],
            json!({"engine_index": 4, "visible": true, "enabled": true})
        );
    }

    #[test]
    fn realcugan_denoise_availability_matches_the_table() {
        assert_eq!(
            table()["realcugan_denoise"],
            json!({
                "0": {"allowed": [0, 1, 2, 3]},
                "1": {"allowed": [0, 3]},
                "2": {"allowed": [0]},
            })
        );
    }

    #[test]
    fn still_slot_capabilities_describe_the_masked_controls() {
        let capabilities = &table()["capabilities"]["image"];
        assert_eq!(
            capabilities["srmd-ncnn-vulkan"],
            json!({"tta": true, "device": true, "tile": true,
                   "per_pass_devices": true, "caffe_settings": false})
        );
        assert_eq!(
            capabilities["srmd-cuda"],
            json!({"tta": false, "device": false, "tile": false,
                   "per_pass_devices": false, "caffe_settings": false})
        );
        assert_eq!(
            capabilities["waifu2x-caffe"],
            json!({"tta": true, "device": false, "tile": false,
                   "per_pass_devices": false, "caffe_settings": true})
        );
    }
}
