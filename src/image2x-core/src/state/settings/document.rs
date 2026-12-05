// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! The settings document: key set, design defaults and value validation.

use std::collections::BTreeMap;

use serde::{Deserialize, Serialize};

use crate::state::settings::qt_ini::{IniMap, IniValue};

#[derive(Clone, Copy, PartialEq)]
pub enum Kind {
    Bool,
    Int,
    Double,
    Text,
    List,
    Variant,
}

/// Key, value kind, and design default as the INI stores it. Lists and variants
/// default to empty, so their default text is unused.
pub type Setting = (&'static str, Kind, &'static str);

/// Every key the settings document owns, with the default the widgets use.
#[rustfmt::skip]
pub const SETTINGS: &[Setting] = &[
    ("settings/VERSION", Kind::Text, ""),
    ("settings/ImageScaleRatio", Kind::Double, "2"),
    ("settings/GIFScaleRatio", Kind::Double, "2"),
    ("settings/VideoScaleRatio", Kind::Double, "2"),
    ("settings/ImageDenoiseLevel", Kind::Int, "2"),
    ("settings/GIFDenoiseLevel", Kind::Int, "2"),
    ("settings/VideoDenoiseLevel", Kind::Int, "2"),
    ("settings/CustResWidth", Kind::Int, "1920"),
    ("settings/CustResHeight", Kind::Int, "1080"),
    ("settings/CustResAspectRatioMode", Kind::Int, "1"),
    ("settings/ImageThreadNum", Kind::Int, "1"),
    ("settings/GIFThreadNumInternal", Kind::Int, "1"),
    ("settings/VideoThreadNumInternal", Kind::Int, "1"),
    ("settings/ImageEngine", Kind::Int, "0"),
    ("settings/GIFEngine", Kind::Int, "0"),
    ("settings/VideoEngine", Kind::Int, "0"),
    ("settings/ImageStyle", Kind::Int, "0"),
    ("settings/ModelVulkan", Kind::Int, "0"),
    ("settings/TileSize", Kind::Int, "128"),
    ("settings/BlockSizeConverter", Kind::Int, "256"),
    ("settings/DisableGPUConverter", Kind::Bool, "false"),
    ("settings/ForceOpenCLConverter", Kind::Bool, "false"),
    ("settings/TTAVulkan", Kind::Bool, "false"),
    ("settings/TTAConverter", Kind::Bool, "false"),
    ("settings/TTA_SRMD", Kind::Bool, "false"),
    ("settings/TileSize_SRMD", Kind::Int, "128"),
    ("settings/TTA_RealCUGAN", Kind::Bool, "false"),
    ("settings/TileSize_RealCUGAN", Kind::Int, "0"),
    ("settings/RealCUGAN_ImageMultiGPU", Kind::Bool, "false"),
    ("settings/RealCUGAN_ImageGPUIds", Kind::Text, ""),
    ("settings/Version_Waifu2xNCNNVulkan", Kind::Int, "0"),
    ("settings/TTA_Waifu2xCaffe", Kind::Bool, "false"),
    ("settings/Model_2D_Waifu2xCaffe", Kind::Int, "1"),
    ("settings/Model_3D_Waifu2xCaffe", Kind::Int, "0"),
    ("settings/ProcessMode_Waifu2xCaffe", Kind::Int, "0"),
    ("settings/BatchSize_Waifu2xCaffe", Kind::Int, "0"),
    ("settings/GPUID_Waifu2xCaffe", Kind::Int, "0"),
    ("settings/SplitSize_Waifu2xCaffe", Kind::Int, "128"),
    ("settings/checkBox_EnableMultiGPU_Waifu2xCaffe", Kind::Bool, "false"),
    ("settings/lineEdit_MultiGPUInfo_Waifu2xCaffe", Kind::Text, "0,1,128:"),
    ("settings/checkBox_TTA_RealsrNCNNVulkan", Kind::Bool, "false"),
    ("settings/comboBox_Model_RealsrNCNNVulkan", Kind::Int, "0"),
    ("settings/spinBox_TileSize_RealsrNCNNVulkan", Kind::Int, "128"),
    ("settings/CurrentGPUID_Waifu2xNCNNVulkan", Kind::Int, "0"),
    ("settings/Available_GPUID_Waifu2xNCNNVulkan", Kind::List, ""),
    ("settings/GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan", Kind::Variant, ""),
    ("settings/checkBox_MultiGPU_Waifu2xNCNNVulkan", Kind::Bool, "false"),
    ("settings/comboBox_GPUID_RealsrNCNNVulkan", Kind::Int, "0"),
    ("settings/Available_GPUID_Realsr_ncnn_vulkan", Kind::List, ""),
    ("settings/GPUIDs_List_MultiGPU_RealsrNcnnVulkan", Kind::Variant, ""),
    ("settings/checkBox_MultiGPU_RealsrNcnnVulkan", Kind::Bool, "false"),
    ("settings/comboBox_TargetProcessor_converter", Kind::Int, "0"),
    ("settings/Available_ProcessorList_converter", Kind::List, ""),
    ("settings/GPUIDs_List_MultiGPU_Waifu2xConverter", Kind::Variant, ""),
    ("settings/checkBox_MultiGPU_Waifu2xConverter", Kind::Bool, "false"),
    ("settings/comboBox_GPUID_srmd", Kind::Int, "0"),
    ("settings/Available_GPUID_srmd", Kind::List, ""),
    ("settings/GPUIDs_List_MultiGPU_SrmdNcnnVulkan", Kind::Variant, ""),
    ("settings/checkBox_MultiGPU_SrmdNCNNVulkan", Kind::Bool, "false"),
    ("settings/ImageEXT", Kind::Text, "png:jpg:jpeg:tif:tiff:bmp"),
    ("settings/VideoEXT", Kind::Text, "mp4:3gp:avi:flv:mkv:mov:mpg:ogg:vob:webm:wmv"),
    ("settings/checkBox_SummaryPopup", Kind::Bool, "true"),
    ("settings/checkBox_DisableResize_gif", Kind::Bool, "false"),
    ("settings/checkBox_AutoSkip_CustomRes", Kind::Bool, "false"),
    ("settings/checkBox_AlwaysPreProcessAlphaPNG", Kind::Bool, "false"),
    ("settings/spinBox_ImageQualityLevel", Kind::Int, "100"),
    ("settings/comboBox_ImageSaveFormat", Kind::Int, "0"),
    ("settings/checkBox_KeepParentFolder", Kind::Bool, "false"),
    ("settings/checkBox_BanGitee", Kind::Bool, "false"),
    ("settings/comboBox_UpdateChannel", Kind::Int, "0"),
    ("settings/checkBox_MinimizeToTaskbar", Kind::Bool, "false"),
    ("settings/checkBox_custres_isAll", Kind::Bool, "false"),
    ("settings/DelOriginal", Kind::Bool, "false"),
    ("settings/OptGIF", Kind::Bool, "false"),
    ("settings/NFSound", Kind::Bool, "true"),
    ("settings/ReProFinFiles", Kind::Bool, "false"),
    ("settings/ShowInterPro", Kind::Bool, "true"),
    ("settings/UpdatePopup", Kind::Bool, "true"),
    ("settings/FileListAutoScroll", Kind::Bool, "true"),
    ("settings/AutoSaveSettings", Kind::Bool, "true"),
    ("settings/AlwaysHideSettings", Kind::Bool, "false"),
    ("settings/AlwaysHideTextBrowser", Kind::Bool, "false"),
    ("settings/ScanSubFolders", Kind::Bool, "true"),
    ("settings/InteractiveFileList", Kind::Bool, "false"),
    ("settings/RetryTimes", Kind::Int, "6"),
    ("settings/AutoDetectAlphaChannel", Kind::Bool, "true"),
    ("settings/PromptWhenExit", Kind::Bool, "true"),
    ("settings/KeepVideoCache", Kind::Bool, "false"),
    ("settings/checkBox_ReplaceOriginalFile", Kind::Bool, "false"),
    ("settings/QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile", Kind::Bool, "false"),
    ("settings/QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal", Kind::Bool, "false"),
    ("settings/ProcessVideoBySegment", Kind::Bool, "true"),
    ("settings/SegmentDuration", Kind::Int, "30"),
    ("settings/AudioDenoise", Kind::Bool, "false"),
    ("settings/AudioDenoiseLevel", Kind::Double, "0.2"),
    ("settings/checkBox_PreProcessImage", Kind::Bool, "false"),
    ("settings/TextBrowserFontSize", Kind::Int, "9"),
    ("settings/Language", Kind::Int, "0"),
    ("settings/GlobalFontSize", Kind::Int, "15"),
    ("settings/CustFont", Kind::Variant, ""),
    ("settings/CustFont_isEnabled", Kind::Bool, "false"),
    ("settings/VideoSettingsIsEnabled", Kind::Bool, "false"),
    ("settings/EncoderVideo", Kind::Text, "libx264"),
    ("settings/EncoderAudio", Kind::Text, "aac"),
    ("settings/PixelFormat", Kind::Text, "yuv420p"),
    ("settings/BitrateVideo", Kind::Int, "6000"),
    ("settings/BitrateAudio", Kind::Int, "320"),
    ("settings/ExtraCommandOutput", Kind::Text, ""),
    ("settings/BitrateVideo2mp4", Kind::Int, "2500"),
    ("settings/BitrateAudio2mp4", Kind::Int, "320"),
    ("settings/vcodecCopy", Kind::Bool, "false"),
    ("settings/acodecCopy", Kind::Bool, "false"),
    ("settings/checkBox_IgnoreFrameRateMode", Kind::Bool, "false"),
    ("settings/ExtraCommand2mp4", Kind::Text, ""),
    ("settings/OutPutPath", Kind::Text, ""),
    ("settings/OutPutPathIsEnabled", Kind::Bool, "false"),
    ("settings/checkBox_OutPath_KeepOriginalFileName", Kind::Bool, "false"),
    ("settings/checkBox_OutPath_Overwrite", Kind::Bool, "false"),
    ("settings/checkBox_AutoOpenOutputPath", Kind::Bool, "false"),
    ("settings/spinBox_OpenCLCommandQueues_A4k", Kind::Int, "0"),
    ("settings/checkBox_OpenCLParallelIO_A4k", Kind::Bool, "false"),
    ("settings/comboBox_GPGPUModel_A4k", Kind::Int, "0"),
    ("settings/checkBox_HDNMode_Anime4k", Kind::Bool, "true"),
    ("settings/checkBox_FastMode_Anime4K", Kind::Bool, "false"),
    ("settings/checkBox_ACNet_Anime4K", Kind::Bool, "false"),
    ("settings/checkBox_GPUMode_Anime4K", Kind::Bool, "false"),
    ("settings/spinBox_Passes_Anime4K", Kind::Int, "2"),
    ("settings/spinBox_PushColorCount_Anime4K", Kind::Int, "2"),
    ("settings/doubleSpinBox_PushColorStrength_Anime4K", Kind::Double, "0.3"),
    ("settings/doubleSpinBox_PushGradientStrength_Anime4K", Kind::Double, "1"),
    ("settings/checkBox_SpecifyGPU_Anime4k", Kind::Bool, "false"),
    ("settings/lineEdit_GPUs_Anime4k", Kind::Text, "0,0:"),
    ("settings/checkBox_EnablePreProcessing_Anime4k", Kind::Bool, "true"),
    ("settings/checkBox_MedianBlur_Pre_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_MeanBlur_Pre_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_CASSharping_Pre_Anime4k", Kind::Bool, "true"),
    ("settings/checkBox_GaussianBlurWeak_Pre_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_GaussianBlur_Pre_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_BilateralFilter_Pre_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_BilateralFilterFaster_Pre_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_EnablePostProcessing_Anime4k", Kind::Bool, "true"),
    ("settings/checkBox_MedianBlur_Post_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_MeanBlur_Post_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_CASSharping_Post_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_GaussianBlurWeak_Post_Anime4k", Kind::Bool, "true"),
    ("settings/checkBox_GaussianBlur_Post_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_BilateralFilter_Post_Anime4k", Kind::Bool, "true"),
    ("settings/checkBox_BilateralFilterFaster_Post_Anime4k", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Waifu2x_Converter", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_SRMD_NCNN_Vulkan", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_SRMD_CUDA", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Anime4k_CPU", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Anime4k_GPU", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_FFmpeg", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_FFprobe", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_ImageMagick", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Gifsicle", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_SoX", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Waifu2x_Caffe_CPU", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Waifu2x_Caffe_GPU", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Waifu2x_Caffe_cuDNN", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_Realsr_NCNN_Vulkan", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_RifeNcnnVulkan", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_CainNcnnVulkan", Kind::Bool, "false"),
    ("settings/checkBox_isCompatible_DainNcnnVulkan", Kind::Bool, "false"),
    ("settings/checkBox_VfiAfterScale_VFI", Kind::Bool, "false"),
    ("settings/checkBox_MultiThread_VFI", Kind::Bool, "false"),
    ("settings/checkBox_AutoAdjustNumOfThreads_VFI", Kind::Bool, "false"),
    ("settings/checkBox_FrameInterpolationOnly_Video", Kind::Bool, "false"),
    ("settings/groupBox_FrameInterpolation", Kind::Bool, "false"),
    ("settings/checkBox_MultiGPU_VFI", Kind::Bool, "false"),
    ("settings/checkBox_TTA_VFI", Kind::Bool, "false"),
    ("settings/checkBox_UHD_VFI", Kind::Bool, "false"),
    ("settings/comboBox_Model_VFI", Kind::Int, "5"),
    ("settings/comboBox_Model_IFRNet", Kind::Int, "1"),
    ("settings/comboBox_GPUID_VFI", Kind::Int, "0"),
    ("settings/Available_GPUID_FrameInterpolation", Kind::List, ""),
    ("settings/lineEdit_MultiGPU_IDs_VFI", Kind::Text, ""),
    ("settings/spinBox_NumOfThreads_VFI", Kind::Int, "0"),
    ("settings/comboBox_Engine_VFI", Kind::Int, "0"),
    ("settings/spinBox_MultipleOfFPS_VFI", Kind::Int, "0"),
    ("settings/spinBox_TileSize_VFI", Kind::Int, "0"),
];

/// One settings value as the UI exchanges it: INI text, a string list, or
/// opaque Qt variant bytes such as a QFont.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
#[serde(untagged)]
pub enum Value {
    Text(String),
    List(Vec<String>),
    Variant(Vec<u8>),
}

pub type Values = BTreeMap<String, Value>;

pub fn spec(key: &str) -> Option<Setting> {
    let key = key.strip_prefix('/').unwrap_or(key);
    SETTINGS.iter().copied().find(|&(name, _, _)| name == key)
}

/// Builds the whole document from the file, filling missing or ill-typed keys
/// with their design default and keeping unknown keys as stored.
pub fn decode(ini: &IniMap) -> Values {
    let mut values = Values::new();
    for &setting in SETTINGS {
        values.insert(setting.0.to_owned(), fallback(setting));
    }
    for (key, value) in ini {
        let parsed = match spec(key) {
            Some((_, kind, _)) => known_value(kind, value),
            None => match value {
                IniValue::String(text) => Some(Value::Text(text.clone())),
                IniValue::List(items) => Some(Value::List(items.clone())),
                IniValue::Variant(bytes) => Some(Value::Variant(bytes.clone())),
                IniValue::Invalid => None,
            },
        };
        if let Some(parsed) = parsed {
            values.insert(key.clone(), parsed);
        }
    }
    values
}

/// Builds the INI document to persist: every owned key validated against the
/// schema, plus unknown keys already on disk so they survive a save.
pub fn encode(values: &Values, existing: &IniMap) -> IniMap {
    let mut ini = IniMap::new();
    for (key, value) in existing {
        if spec(key).is_none() && !reserved(key) {
            ini.insert(key.clone(), value.clone());
        }
    }
    // The UI sends keys in Qt's "/settings/Name" form; store the canonical form.
    let owned: BTreeMap<&str, &Value> = values
        .iter()
        .map(|(key, value)| (key.strip_prefix('/').unwrap_or(key), value))
        .collect();
    for &setting in SETTINGS {
        let value = owned
            .get(setting.0)
            .and_then(|value| checked_value(setting.1, value))
            .unwrap_or_else(|| fallback(setting));
        ini.insert(setting.0.to_owned(), to_ini(&value));
    }
    for (key, value) in &owned {
        if spec(key).is_none() && !reserved(key) {
            ini.insert((*key).to_owned(), to_ini(value));
        }
    }
    ini
}

fn fallback(setting: Setting) -> Value {
    match setting.1 {
        Kind::List => Value::List(Vec::new()),
        Kind::Variant => Value::Variant(Vec::new()),
        _ => Value::Text(setting.2.to_owned()),
    }
}

fn known_value(kind: Kind, value: &IniValue) -> Option<Value> {
    match (kind, value) {
        (Kind::Bool, IniValue::String(text)) if is_bool(text) => Some(Value::Text(text.clone())),
        (Kind::Int, IniValue::String(text)) if text.trim().parse::<i32>().is_ok() => {
            Some(Value::Text(text.clone()))
        }
        (Kind::Double, IniValue::String(text)) if text.trim().parse::<f64>().is_ok() => {
            Some(Value::Text(text.clone()))
        }
        (Kind::Text, IniValue::String(text)) => Some(Value::Text(text.clone())),
        (Kind::List, IniValue::List(items)) => Some(Value::List(items.clone())),
        (Kind::List, IniValue::String(text)) => Some(Value::List(vec![text.clone()])),
        (Kind::Variant, IniValue::Variant(bytes)) => Some(Value::Variant(bytes.clone())),
        _ => None,
    }
}

fn checked_value(kind: Kind, value: &Value) -> Option<Value> {
    match (kind, value) {
        (Kind::Bool, Value::Text(text)) if is_bool(text) => Some(value.clone()),
        (Kind::Int, Value::Text(text)) if text.trim().parse::<i32>().is_ok() => Some(value.clone()),
        (Kind::Double, Value::Text(text)) if text.trim().parse::<f64>().is_ok() => {
            Some(value.clone())
        }
        (Kind::Text, Value::Text(_)) => Some(value.clone()),
        (Kind::List, Value::List(_)) => Some(value.clone()),
        (Kind::List, Value::Text(text)) => Some(Value::List(vec![text.clone()])),
        (Kind::Variant, Value::Variant(_)) => Some(value.clone()),
        _ => None,
    }
}

fn to_ini(value: &Value) -> IniValue {
    match value {
        Value::Text(text) => IniValue::String(text.clone()),
        Value::List(items) => IniValue::List(items.clone()),
        Value::Variant(bytes) => IniValue::Variant(bytes.clone()),
    }
}

fn is_bool(text: &str) -> bool {
    ["true", "false", "1", "0"]
        .iter()
        .any(|word| text.eq_ignore_ascii_case(word))
}

fn reserved(key: &str) -> bool {
    matches!(
        key,
        "settings/__image2x_reset"
            | "settings/__image2x_migration_complete"
            | "/settings/__image2x_reset"
            | "/settings/__image2x_migration_complete"
            | "Warning/."
            | "/Warning/."
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::settings::qt_ini;

    fn sample(kind: Kind) -> Value {
        match kind {
            Kind::Bool => Value::Text("true".to_owned()),
            Kind::Int => Value::Text("7".to_owned()),
            Kind::Double => Value::Text("1.5".to_owned()),
            Kind::Text => Value::Text("a, b; c \"quoted\"".to_owned()),
            Kind::List => Value::List(vec!["GPU 0".to_owned(), "GPU 1".to_owned()]),
            Kind::Variant => Value::Variant(vec![0, 1, 2, 64, 255]),
        }
    }

    fn document() -> Values {
        SETTINGS
            .iter()
            .map(|&(key, kind, _)| (key.to_owned(), sample(kind)))
            .collect()
    }

    #[test]
    fn every_key_round_trips_through_the_file() {
        let values = document();
        assert_eq!(values.len(), SETTINGS.len());

        let bytes = qt_ini::write(&encode(&values, &IniMap::new()), true).unwrap();
        let parsed = qt_ini::parse(&bytes, true).unwrap();
        assert_eq!(parsed.len(), SETTINGS.len());

        let decoded = decode(&parsed);
        assert_eq!(decoded, values);
        assert_eq!(
            qt_ini::write(&encode(&decoded, &parsed), true).unwrap(),
            bytes
        );
    }

    #[test]
    fn legacy_file_loads_defaults_and_keeps_unknown_keys() {
        let legacy = "\u{feff}[settings]\n\
            VERSION=1.6.1\n\
            ImageScaleRatio=not-a-double\n\
            ImageDenoiseLevel=not-an-int\n\
            TTAVulkan=maybe\n\
            TileSize=\"512\"\n\
            Available_GPUID_Waifu2xNCNNVulkan=\"GPU 0\", \"GPU 1\"\n\
            CustFont=@Invalid()\n\
            UnknownThing=keep me\n\
            \n";
        let parsed = qt_ini::parse(legacy.as_bytes(), true).unwrap();
        let decoded = decode(&parsed);

        assert_eq!(decoded.len(), SETTINGS.len() + 1);
        assert_eq!(
            decoded["settings/ImageScaleRatio"],
            Value::Text("2".to_owned())
        );
        assert_eq!(
            decoded["settings/ImageDenoiseLevel"],
            Value::Text("2".to_owned())
        );
        assert_eq!(
            decoded["settings/TTAVulkan"],
            Value::Text("false".to_owned())
        );
        assert_eq!(decoded["settings/TileSize"], Value::Text("512".to_owned()));
        assert_eq!(
            decoded["settings/Available_GPUID_Waifu2xNCNNVulkan"],
            Value::List(vec!["GPU 0".to_owned(), "GPU 1".to_owned()])
        );
        assert_eq!(decoded["settings/CustFont"], Value::Variant(Vec::new()));
        assert_eq!(
            decoded["settings/ImageEXT"],
            Value::Text("png:jpg:jpeg:tif:tiff:bmp".to_owned())
        );
        assert_eq!(
            decoded["settings/UnknownThing"],
            Value::Text("keep me".to_owned())
        );

        // The UI sends only the keys it owns; unknown keys still survive the save.
        let mut owned = decoded.clone();
        owned.remove("settings/UnknownThing");
        let bytes = qt_ini::write(&encode(&owned, &parsed), true).unwrap();
        let saved = qt_ini::parse(&bytes, true).unwrap();
        assert_eq!(
            saved["settings/UnknownThing"],
            IniValue::String("keep me".to_owned())
        );
        assert_eq!(
            saved["settings/ImageDenoiseLevel"],
            IniValue::String("2".to_owned())
        );
        assert_eq!(
            saved["settings/TTAVulkan"],
            IniValue::String("false".to_owned())
        );
    }

    #[test]
    fn accepts_the_ui_prefix_form() {
        let mut values = Values::new();
        values.insert(
            "/settings/TileSize".to_owned(),
            Value::Text("64".to_owned()),
        );
        let ini = encode(&values, &IniMap::new());
        assert_eq!(ini.len(), SETTINGS.len());
        assert_eq!(ini["settings/TileSize"], IniValue::String("64".to_owned()));
    }

    #[test]
    fn writes_the_qt_ini_layout() {
        let bytes = qt_ini::write(&encode(&Values::new(), &IniMap::new()), true).unwrap();
        let text = String::from_utf8(bytes).unwrap();
        assert!(text.starts_with("[settings]\n"));
        assert!(text.ends_with("\n\n"));
        assert!(text.contains("\nImageScaleRatio=2\n"));
        assert!(text.contains("\nTileSize=128\n"));
        assert!(text.contains("\nCustFont=@Variant()\n"));
        assert!(text.contains("\nAvailable_GPUID_srmd=@Invalid()\n"));
        assert!(text.contains("\ncheckBox_SummaryPopup=true\n"));
        assert_eq!(text.matches('=').count(), SETTINGS.len());
    }
}
