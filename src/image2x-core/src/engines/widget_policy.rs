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

use crate::runtime::engine_identity::Workload;
use crate::runtime::{CAIN_NCNN_VULKAN, DAIN_NCNN_VULKAN, IFRNET_NCNN_VULKAN, RIFE_NCNN_VULKAN};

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
    /// The TTA checkbox the engine reads; absent when it applies no TTA.
    tta: Option<&'static str>,
    /// The GPU selector the engine reads; absent when it takes no device.
    device: Option<&'static str>,
    /// The tile size spin box the engine reads; absent when it takes no tile.
    tile: Option<&'static str>,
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
                tta: Some("checkBox_TTA_srmd"),
                device: Some("comboBox_GPUID_srmd"),
                tile: Some("spinBox_TileSize_srmd"),
                per_pass_devices: true,
                caffe_settings: false,
            },
        ),
        (
            SRMD_CUDA,
            Capability {
                tta: None,
                device: None,
                tile: None,
                per_pass_devices: false,
                caffe_settings: false,
            },
        ),
        (
            WAIFU2X_CAFFE,
            Capability {
                tta: Some("checkBox_TTA_Waifu2xCaffe"),
                device: None,
                tile: None,
                per_pass_devices: false,
                caffe_settings: true,
            },
        ),
    ])
}

/// The row a newly detected device adds. `disable_new_rows` marks the engines
/// whose detected devices start disabled once the list already holds one row.
#[derive(Clone, Debug, PartialEq, Serialize)]
struct DetectedRow {
    tile: &'static str,
    disable_new_rows: bool,
}

fn device_defaults() -> BTreeMap<&'static str, DetectedRow> {
    BTreeMap::from([
        (
            "waifu2x-ncnn-vulkan",
            DetectedRow {
                tile: "100",
                disable_new_rows: false,
            },
        ),
        (
            "srmd-ncnn-vulkan",
            DetectedRow {
                tile: "100",
                disable_new_rows: false,
            },
        ),
        (
            "realsr-ncnn-vulkan",
            DetectedRow {
                tile: "100",
                disable_new_rows: false,
            },
        ),
        (
            "waifu2x-converter",
            DetectedRow {
                tile: "300",
                disable_new_rows: true,
            },
        ),
    ])
}

/// Only the Caffe CPU mode refuses the per-device workers the toggle enables.
fn caffe_process() -> BTreeMap<i64, bool> {
    BTreeMap::from([(0, false), (1, true), (2, true)])
}

/// The model selector behind one animation engine row.
///
/// `select_widget` picks a table or text entry by its value; `index_widget`
/// (or the per-entry `index_widgets`) picks within the chosen list. Both name
/// widgets, so the Qt owner applies the row as data and keeps no engine switch.
fn identity_model() -> Value {
    json!({"kind": "identity"})
}

fn table_model(
    select: Option<&str>,
    select_fallback: &str,
    index_widget: Option<&str>,
    index_widgets: Option<Value>,
    index_fallback: &str,
    tables: Value,
) -> Value {
    let mut row = json!({"kind": "table", "index_fallback": index_fallback, "tables": tables});
    if let Some(select) = select {
        row["select_widget"] = select.into();
        row["select_fallback"] = select_fallback.into();
    }
    if let Some(index_widget) = index_widget {
        row["index_widget"] = index_widget.into();
    }
    if let Some(index_widgets) = index_widgets {
        row["index_widgets"] = index_widgets;
    }
    row
}

fn text_model(select: &str, widgets: Value) -> Value {
    json!({"kind": "text", "select_widget": select, "select_fallback": "last",
           "text_widgets": widgets})
}

/// The animation settings row per still selector index.
///
/// `extra` names the only rows that add engine-specific settings on top of the
/// shared fields: the converter processor, the Caffe settings or Anime4K.
fn gif_engines() -> BTreeMap<i64, Value> {
    BTreeMap::from([
        (
            0,
            json!({
                "block": "waifu2x",
                "model": table_model(
                    Some("comboBox_model_vulkan"), "first",
                    Some("comboBox_ImageStyle"), None, "last",
                    json!({
                        "0": ["waifu2x-upconv-anime", "waifu2x-upconv-photo"],
                        "1": ["waifu2x-cunet", "waifu2x-cunet"],
                    })),
                "gpu": {"widget": "comboBox_GPUID"},
                "tile": {"widget": "spinBox_TileSize"},
                "tta": {"widget": "checkBox_TTA_vulkan"},
                "multi": {"widget": "checkBox_MultiGPU_Waifu2xNCNNVulkan",
                          "requires": {"widget": "comboBox_version_Waifu2xNCNNVulkan",
                                       "value": 0}},
            }),
        ),
        (
            1,
            json!({
                "block": "converter",
                "model": identity_model(),
                "gpu": {"widget": "comboBox_TargetProcessor_converter"},
                "tile": {"widget": "spinBox_BlockSize_converter"},
                "tta": {"widget": "checkBox_TTA_converter"},
                "multi": {"widget": "checkBox_MultiGPU_Waifu2xConverter"},
            }),
        ),
        (
            2,
            json!({
                "block": "srmd",
                "model": identity_model(),
                "gpu": {"widget": "comboBox_GPUID_srmd"},
                "tile": {"widget": "spinBox_TileSize_srmd"},
                "tta": {"widget": "checkBox_TTA_srmd"},
                "multi": {"widget": "checkBox_MultiGPU_SrmdNCNNVulkan"},
            }),
        ),
        (
            3,
            json!({
                "block": "anime4k",
                "model": identity_model(),
                "gpu": {"value": "auto"},
                "multi": {"widget": "checkBox_GPUMode_Anime4K",
                          "requires": {"widget": "checkBox_SpecifyGPU_Anime4k"}},
            }),
        ),
        (
            4,
            json!({
                "block": "caffe",
                "model": table_model(
                    Some("comboBox_ImageStyle_Waifu2xCaffe"), "last",
                    None,
                    Some(json!({
                        "0": "comboBox_Model_2D_Waifu2xCaffe",
                        "1": "comboBox_Model_3D_Waifu2xCaffe",
                    })),
                    "invalid",
                    json!({
                        "0": ["anime_style_art", "anime_style_art_rgb", "cunet", "photo",
                              "upconv_7_anime_style_art_rgb", "upconv_7_photo", "upresnet10"],
                        "1": ["upconv_7_photo", "photo"],
                    })),
                "tta": {"widget": "checkBox_TTA_Waifu2xCaffe"},
            }),
        ),
        (
            5,
            json!({
                "block": "realsr",
                "model": table_model(
                    None, "first", Some("comboBox_Model_RealsrNCNNVulkan"), None, "last",
                    json!({"0": ["realsr-df2k-jpeg", "realsr-df2k"]})),
                "gpu": {"widget": "comboBox_GPUID_RealsrNCNNVulkan"},
                "tile": {"widget": "spinBox_TileSize_RealsrNCNNVulkan"},
                "tta": {"widget": "checkBox_TTA_RealsrNCNNVulkan"},
                "multi": {"widget": "checkBox_MultiGPU_RealsrNcnnVulkan"},
            }),
        ),
        (6, json!({"block": "srmd_cuda", "model": identity_model()})),
        (
            7,
            json!({
                "block": "realesrgan",
                "model": text_model("comboBox_ImageStyle_RealESRGAN",
                    json!({"0": "comboBox_Model_2D_RealESRGAN",
                           "1": "comboBox_Model_3D_RealESRGAN"})),
                "gpu": {"widget": "comboBox_GPUID_RealESRGAN"},
                "tile": {"widget": "spinBox_TileSize_RealESRGAN"},
                "tta": {"widget": "checkBox_TTA_RealESRGAN"},
                "multi": {"widget": "checkBox_TTA_RealESRGAN"},
            }),
        ),
        (
            8,
            json!({
                "block": "realcugan",
                "model": table_model(
                    None, "first", Some("comboBox_ModelVariant_RealCUGAN"), None, "invalid",
                    json!({"0": ["models-se", "models-pro", "models-nose"]})),
                "gpu": {"widget": "comboBox_GPUID_RealCUGAN"},
                "tile": {"widget": "spinBox_retry"},
                "tta": {"widget": "checkBox_OutPath_isEnabled"},
                "multi": {"widget": "checkBox_OutPath_isEnabled"},
                "always_use_2x": "checkBox_AlwaysUse2x_RealCUGAN",
            }),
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

/// The video encoder values the reset button restores.
fn video_defaults() -> Value {
    json!({
        "pixel_format": "yuv420p",
        "video_encoder": "libx264",
        "audio_encoder": "aac",
        "video_bitrate": 6000,
        "audio_bitrate": 320,
        "video_bitrate_2mp4": 2500,
        "audio_bitrate_2mp4": 320,
        "video_copy": false,
        "audio_copy": false,
    })
}

/// The model selector and the controls each frame-interpolation engine honours.
///
/// RIFE and IFRNet take the model the user picks; CAIN and DAIN fix theirs.
/// The Qt owner applies a row as data, so its engine selector keeps no switch.
fn vfi_engines() -> BTreeMap<i64, Value> {
    let mut rows = BTreeMap::new();
    for (index, selector) in Workload::FrameInterpolation.selectors().iter().enumerate() {
        let (model_widget, model_enabled, tta, uhd, tile) = match selector.engine {
            RIFE_NCNN_VULKAN => ("comboBox_Model_VFI", true, true, true, false),
            CAIN_NCNN_VULKAN => ("comboBox_Model_VFI", false, false, false, false),
            DAIN_NCNN_VULKAN => ("comboBox_Model_VFI", false, false, false, true),
            IFRNET_NCNN_VULKAN => ("comboBox_Model_IFRNet", true, true, true, false),
            _ => continue,
        };
        rows.insert(
            index as i64,
            json!({
                "engine": selector.engine,
                "model_widget": model_widget,
                "model_enabled": model_enabled,
                "tta": tta,
                "uhd": uhd,
                "tile": tile,
            }),
        );
    }
    rows
}

/// The save formats that take a quality level; the others lock the widget.
fn image_save_format() -> Value {
    json!({"quality_formats": ["png", "jpg", "webp"], "locked_quality": 100})
}

/// How the frame multiplier steps for each interpolation engine.
///
/// DAIN accepts any integer multiple; the other engines halve and double.
fn frame_multiple_steps() -> BTreeMap<i64, &'static str> {
    let mut steps = BTreeMap::new();
    for (index, selector) in Workload::FrameInterpolation.selectors().iter().enumerate() {
        let step = if selector.engine == DAIN_NCNN_VULKAN {
            "linear"
        } else {
            "power_of_two"
        };
        steps.insert(index as i64, step);
    }
    steps
}

fn doubling_steps() -> Value {
    let mut values = serde_json::Map::new();
    let mut value = 2_i64;
    while value <= 999_999_999 {
        values.insert(
            value.to_string(),
            json!({
                "down": (value / 2).max(2),
                "up": if value <= 999_999_999 / 2 { json!(value * 2) } else { Value::Null },
            }),
        );
        value *= 2;
    }
    Value::Object(values)
}

/// The step policy of every button that doubles, halves or increments a level.
///
/// `values` is the core-computed transition table for the non-linear controls.
fn spin_steps() -> Value {
    json!({
        "spinBox_MultipleOfFPS_VFI": {
            "minimum": 2,
            "maximum": 999_999_999,
            "values": doubling_steps(),
            "per_engine": frame_multiple_steps(),
        },
        "spinBox_SplitSize_Waifu2xCaffe": {
            "minimum": 2,
            "maximum": 999_999_999,
            "factor": 2,
            "values": doubling_steps(),
        },
    })
}

/// Admissible tile and block sizes for the NCNN-Vulkan style engines.
///
/// The engines only accept powers of two; the largest one stays below the
/// billion mark the button steps used to cap by hand.
fn tile_sizes() -> Vec<i64> {
    (0..=29).map(|power| 1_i64 << power).collect()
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
        // The row a newly detected device adds, per engine.
        "device_defaults": device_defaults(),
        // The Caffe process choices that keep the per-device worker toggles.
        "caffe_process": caffe_process(),
        // The animation settings row per still selector index.
        "gif_engines": gif_engines(),
        // The frame-interpolation row per VFI selector index.
        "vfi_engines": vfi_engines(),
        "image_save_format": image_save_format(),
        "output_conflicts": {
            "delete_original": {"disable_replace": true, "clear_replace": true},
            "output_folder": {"disable_replace": true, "clear_replace": true},
            "replace_original": {"disable_output_folder": true, "disable_delete": true},
        },
        "video_defaults": video_defaults(),
        "spin_steps": spin_steps(),
        // The Anime4K model whose OpenCL controls follow the GPU mode.
        "anime4k_opencl": {
            "model_text": "opencl",
            "requires_widget": "checkBox_GPUMode_Anime4K",
            "widgets": ["spinBox_OpenCLCommandQueues_A4k", "checkBox_OpenCLParallelIO_A4k"],
        },

        // The values the tile and block-size buttons step through.
        "tile_sizes": tile_sizes(),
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
    fn still_slot_capabilities_name_the_controls_each_engine_reads() {
        let capabilities = &table()["capabilities"]["image"];
        assert_eq!(
            capabilities["srmd-ncnn-vulkan"],
            json!({"tta": "checkBox_TTA_srmd", "device": "comboBox_GPUID_srmd",
                   "tile": "spinBox_TileSize_srmd",
                   "per_pass_devices": true, "caffe_settings": false})
        );
        assert_eq!(
            capabilities["srmd-cuda"],
            json!({"tta": null, "device": null, "tile": null,
                   "per_pass_devices": false, "caffe_settings": false})
        );
        assert_eq!(
            capabilities["waifu2x-caffe"],
            json!({"tta": "checkBox_TTA_Waifu2xCaffe", "device": null, "tile": null,
                   "per_pass_devices": false, "caffe_settings": true})
        );
    }

    #[test]
    fn detected_devices_seed_their_engines_tile() {
        let defaults = &table()["device_defaults"];
        assert_eq!(
            defaults["waifu2x-converter"],
            json!({"tile": "300", "disable_new_rows": true})
        );
        for engine in [
            "waifu2x-ncnn-vulkan",
            "srmd-ncnn-vulkan",
            "realsr-ncnn-vulkan",
        ] {
            assert_eq!(defaults[engine]["tile"], json!("100"), "{engine}");
            assert_eq!(
                defaults[engine]["disable_new_rows"],
                json!(false),
                "{engine}"
            );
        }
        assert!(defaults.get("anime4k").is_none());
    }

    #[test]
    fn only_the_caffe_cpu_mode_drops_the_device_toggle() {
        assert_eq!(
            table()["caffe_process"],
            json!({"0": false, "1": true, "2": true})
        );
    }

    #[test]
    fn animation_rows_name_their_settings_block() {
        let table = table();
        let rows = table["gif_engines"].as_object().expect("animation rows");
        let blocks: Vec<&str> = (0..=8)
            .map(|index| {
                rows[&index.to_string()]["block"]
                    .as_str()
                    .expect("block name")
            })
            .collect();
        assert_eq!(
            blocks,
            [
                "waifu2x",
                "converter",
                "srmd",
                "anime4k",
                "caffe",
                "realsr",
                "srmd_cuda",
                "realesrgan",
                "realcugan"
            ]
        );
        assert!(rows.get("9").is_none());
    }

    #[test]
    fn animation_model_tables_match_the_widget_lists() {
        let table = table();
        let rows = &table["gif_engines"];
        // Waifu2x: the variant picks the table, the style picks the entry.
        assert_eq!(
            rows["0"]["model"]["tables"],
            json!({
                "0": ["waifu2x-upconv-anime", "waifu2x-upconv-photo"],
                "1": ["waifu2x-cunet", "waifu2x-cunet"],
            })
        );
        // Caffe: the style picks both the model widget and its list.
        assert_eq!(
            rows["4"]["model"]["index_widgets"],
            json!({"0": "comboBox_Model_2D_Waifu2xCaffe",
                   "1": "comboBox_Model_3D_Waifu2xCaffe"})
        );
        assert_eq!(
            rows["4"]["model"]["tables"]["1"],
            json!(["upconv_7_photo", "photo"])
        );
        // RealESRGAN reads the selected model's text.
        assert_eq!(rows["7"]["model"]["kind"], "text");
        assert_eq!(
            rows["7"]["model"]["text_widgets"],
            json!({"0": "comboBox_Model_2D_RealESRGAN",
                   "1": "comboBox_Model_3D_RealESRGAN"})
        );
        // Real-CUGAN rejects a variant outside its list.
        assert_eq!(rows["8"]["model"]["index_fallback"], "invalid");
        assert_eq!(
            rows["8"]["model"]["tables"]["0"],
            json!(["models-se", "models-pro", "models-nose"])
        );
        // Engines without their own model selector use the identity model.
        for index in [1, 2, 3, 6] {
            assert_eq!(rows[&index.to_string()]["model"]["kind"], "identity");
        }
    }

    #[test]
    fn animation_rows_name_the_shared_widgets() {
        let table = table();
        let rows = &table["gif_engines"];
        assert_eq!(rows["0"]["gpu"]["widget"], "comboBox_GPUID");
        assert_eq!(rows["0"]["multi"]["requires"]["value"], json!(0));
        assert_eq!(rows["3"]["gpu"], json!({"value": "auto"}));
        assert_eq!(
            rows["3"]["multi"]["requires"]["widget"],
            "checkBox_SpecifyGPU_Anime4k"
        );
        assert_eq!(rows["8"]["tile"]["widget"], "spinBox_retry");
        assert_eq!(rows["8"]["multi"]["widget"], "checkBox_OutPath_isEnabled");
        assert_eq!(rows["8"]["always_use_2x"], "checkBox_AlwaysUse2x_RealCUGAN");
        for index in [1, 2, 4, 5, 7] {
            assert!(rows[&index.to_string()]["always_use_2x"].is_null());
        }
        assert_eq!(rows["6"].get("gpu"), None);
        assert_eq!(rows["7"]["multi"]["widget"], "checkBox_TTA_RealESRGAN");
    }

    #[test]
    fn video_reset_restores_the_encoder_defaults() {
        assert_eq!(
            table()["video_defaults"],
            json!({
                "pixel_format": "yuv420p",
                "video_encoder": "libx264",
                "audio_encoder": "aac",
                "video_bitrate": 6000,
                "audio_bitrate": 320,
                "video_bitrate_2mp4": 2500,
                "audio_bitrate_2mp4": 320,
                "video_copy": false,
                "audio_copy": false,
            })
        );
    }

    #[test]
    fn frame_engines_name_their_model_and_controls() {
        let rows = &table()["vfi_engines"];
        let engines: Vec<&str> = (0..4)
            .map(|index| rows[&index.to_string()]["engine"].as_str().expect("engine"))
            .collect();
        assert_eq!(
            engines,
            [
                "rife-ncnn-vulkan",
                "cain-ncnn-vulkan",
                "dain-ncnn-vulkan",
                "ifrnet-ncnn-vulkan"
            ]
        );
        // RIFE and IFRNet pick the model; CAIN and DAIN lock the widget.
        for (index, enabled) in [(0, true), (1, false), (2, false), (3, true)] {
            let row = &rows[&index.to_string()];
            assert_eq!(row["model_enabled"], json!(enabled), "{index}");
            assert_eq!(row["tta"], json!(enabled), "{index}");
            assert_eq!(row["uhd"], json!(enabled), "{index}");
        }
        // Only DAIN honours the tile size; only IFRNet owns the second model list.
        for index in [0, 1, 3] {
            assert_eq!(rows[&index.to_string()]["tile"], json!(false), "{index}");
        }
        assert_eq!(rows["2"]["tile"], json!(true));
        assert_eq!(rows["0"]["model_widget"], json!("comboBox_Model_VFI"));
        assert_eq!(rows["3"]["model_widget"], json!("comboBox_Model_IFRNet"));
        assert!(rows.get("4").is_none());
    }

    #[test]
    fn only_the_quality_formats_unlock_the_quality_widget() {
        assert_eq!(
            table()["image_save_format"],
            json!({"quality_formats": ["png", "jpg", "webp"], "locked_quality": 100})
        );
    }

    #[test]
    fn frame_multiple_steps_only_dain_linearly() {
        let steps = &table()["spin_steps"];
        assert_eq!(steps["spinBox_MultipleOfFPS_VFI"]["minimum"], json!(2));
        assert_eq!(
            steps["spinBox_MultipleOfFPS_VFI"]["maximum"],
            json!(999_999_999)
        );
        assert_eq!(
            steps["spinBox_MultipleOfFPS_VFI"]["values"]["8"],
            json!({"down": 4, "up": 16})
        );
        assert_eq!(
            steps["spinBox_MultipleOfFPS_VFI"]["per_engine"],
            json!({
                "0": "power_of_two",
                "1": "power_of_two",
                "2": "linear",
                "3": "power_of_two",
            })
        );
        // The Caffe block size has no per-engine row: it always doubles.
        assert_eq!(
            steps["spinBox_SplitSize_Waifu2xCaffe"]["values"]["8"],
            json!({"down": 4, "up": 16})
        );
        assert_eq!(steps["spinBox_SplitSize_Waifu2xCaffe"]["factor"], json!(2));
    }

    #[test]
    fn opencl_controls_follow_the_anime4k_gpu_mode() {
        assert_eq!(
            table()["anime4k_opencl"],
            json!({
                "model_text": "opencl",
                "requires_widget": "checkBox_GPUMode_Anime4K",
                "widgets": ["spinBox_OpenCLCommandQueues_A4k",
                            "checkBox_OpenCLParallelIO_A4k"],
            })
        );
    }

    #[test]
    fn tile_sizes_are_powers_of_two_below_one_billion() {
        let sizes = table()["tile_sizes"]
            .as_array()
            .cloned()
            .expect("tile sizes");
        let values: Vec<i64> = sizes
            .iter()
            .map(|size| size.as_i64().expect("tile size"))
            .collect();
        assert_eq!(values.len(), 30);
        assert_eq!(values.first(), Some(&1));
        assert_eq!(values.last(), Some(&536_870_912));
        assert!(values.iter().all(|size| (*size as u64).is_power_of_two()));
        assert!(values.iter().all(|size| *size < 1_000_000_000));
    }
}
