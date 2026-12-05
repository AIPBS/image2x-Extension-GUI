// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! The settings document: key set, UI bindings, design defaults and value
//! validation.

use std::collections::{BTreeMap, HashMap};

use serde::{Deserialize, Serialize};
use serde_json::{Map, Value as Json};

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

impl Kind {
    /// The name the UI uses to convert a stored value for its widget.
    fn name(self) -> &'static str {
        match self {
            Kind::Bool => "bool",
            Kind::Int => "int",
            Kind::Double => "double",
            Kind::Text => "text",
            Kind::List => "list",
            Kind::Variant => "variant",
        }
    }
}

/// The step the UI runs around a key's value. The schema names it so the
/// applying order stays with the keys rather than with the applier.
#[derive(Clone, Copy, PartialEq)]
pub enum Phase {
    None,
    Before,
    Instead,
    After,
}

impl Phase {
    /// The name the UI uses to pick the step it runs for a key.
    fn name(self) -> &'static str {
        match self {
            Phase::None => "none",
            Phase::Before => "before",
            Phase::Instead => "instead",
            Phase::After => "after",
        }
    }
}

/// Where the UI applies a key: a widget it looks up by object name, a member
/// the main window owns, or a member mirrored into the widget that shows it.
#[derive(Clone, Copy)]
pub enum Target {
    Widget(&'static str),
    WidgetAndMember(&'static str, &'static str),
    Member(&'static str),
}

fn widget_name(target: Target) -> Option<&'static str> {
    match target {
        Target::Widget(name) | Target::WidgetAndMember(name, _) => Some(name),
        Target::Member(_) => None,
    }
}

/// One owned key: name, value kind, design default as the INI stores it, and
/// the UI binding. Lists and variants default to empty, so their default text
/// is unused.
#[derive(Clone, Copy)]
pub struct Setting {
    pub key: &'static str,
    pub kind: Kind,
    pub default: &'static str,
    pub target: Target,
    /// Applied after the UI refresh handlers, which rewrite the widget's range.
    pub deferred: bool,
    /// Written from the UI but never applied back: the running version string.
    pub output_only: bool,
    /// The UI step this key runs before, instead of, or after its value.
    pub phase: Phase,
    /// The value indexes the widget's own option list, so a stored index that
    /// list cannot hold keeps the design default.
    pub bounded: bool,
}

const fn widget(
    key: &'static str,
    kind: Kind,
    default: &'static str,
    name: &'static str,
) -> Setting {
    Setting {
        key,
        kind,
        default,
        target: Target::Widget(name),
        deferred: false,
        output_only: false,
        phase: Phase::None,
        bounded: false,
    }
}

const fn mirrored_widget(
    key: &'static str,
    kind: Kind,
    default: &'static str,
    name: &'static str,
    member: &'static str,
) -> Setting {
    Setting {
        key,
        kind,
        default,
        target: Target::WidgetAndMember(name, member),
        deferred: false,
        output_only: false,
        phase: Phase::None,
        bounded: false,
    }
}

const fn member(
    key: &'static str,
    kind: Kind,
    default: &'static str,
    name: &'static str,
) -> Setting {
    Setting {
        key,
        kind,
        default,
        target: Target::Member(name),
        deferred: false,
        output_only: false,
        phase: Phase::None,
        bounded: false,
    }
}

const fn deferred_widget(
    key: &'static str,
    kind: Kind,
    default: &'static str,
    name: &'static str,
) -> Setting {
    Setting {
        deferred: true,
        ..widget(key, kind, default, name)
    }
}

const fn hooked(setting: Setting, phase: Phase) -> Setting {
    Setting { phase, ..setting }
}

const fn option_bounded(setting: Setting) -> Setting {
    Setting {
        bounded: true,
        ..setting
    }
}

const fn output_member(
    key: &'static str,
    kind: Kind,
    default: &'static str,
    name: &'static str,
) -> Setting {
    Setting {
        output_only: true,
        ..member(key, kind, default, name)
    }
}

/// Every key the settings document owns, in the order the UI applies it, with
/// the default the widgets use.
#[rustfmt::skip]
pub const SETTINGS: &[Setting] = &[
    output_member("settings/VERSION", Kind::Text, "", "VERSION"),
    widget("settings/GlobalFontSize", Kind::Int, "15", "spinBox_GlobalFontSize"),
    widget("settings/CustFont", Kind::Variant, "", "fontComboBox_CustFont"),
    hooked(widget("settings/CustFont_isEnabled", Kind::Bool, "false", "checkBox_isCustFontEnable"), Phase::After),
    widget("settings/ImageScaleRatio", Kind::Double, "2", "doubleSpinBox_ScaleRatio_image"),
    widget("settings/GIFScaleRatio", Kind::Double, "2", "doubleSpinBox_ScaleRatio_gif"),
    widget("settings/VideoScaleRatio", Kind::Double, "2", "doubleSpinBox_ScaleRatio_video"),
    widget("settings/CustResWidth", Kind::Int, "1920", "spinBox_CustRes_width"),
    widget("settings/CustResHeight", Kind::Int, "1080", "spinBox_CustRes_height"),
    widget("settings/CustResAspectRatioMode", Kind::Int, "1", "comboBox_AspectRatio_custRes"),
    widget("settings/ImageThreadNum", Kind::Int, "1", "spinBox_ThreadNum_image"),
    widget("settings/GIFThreadNumInternal", Kind::Int, "1", "spinBox_ThreadNum_gif_internal"),
    widget("settings/VideoThreadNumInternal", Kind::Int, "1", "spinBox_ThreadNum_video_internal"),
    widget("settings/ImageEngine", Kind::Int, "0", "comboBox_Engine_Image"),
    widget("settings/GIFEngine", Kind::Int, "0", "comboBox_Engine_GIF"),
    widget("settings/VideoEngine", Kind::Int, "0", "comboBox_Engine_Video"),
    widget("settings/ImageStyle", Kind::Int, "0", "comboBox_ImageStyle"),
    widget("settings/ModelVulkan", Kind::Int, "0", "comboBox_model_vulkan"),
    widget("settings/TileSize", Kind::Int, "128", "spinBox_TileSize"),
    widget("settings/BlockSizeConverter", Kind::Int, "256", "spinBox_BlockSize_converter"),
    widget("settings/DisableGPUConverter", Kind::Bool, "false", "checkBox_DisableGPU_converter"),
    widget("settings/ForceOpenCLConverter", Kind::Bool, "false", "checkBox_ForceOpenCL_converter"),
    widget("settings/TTAVulkan", Kind::Bool, "false", "checkBox_TTA_vulkan"),
    widget("settings/TTAConverter", Kind::Bool, "false", "checkBox_TTA_converter"),
    widget("settings/TTA_SRMD", Kind::Bool, "false", "checkBox_TTA_srmd"),
    widget("settings/TileSize_SRMD", Kind::Int, "128", "spinBox_TileSize_srmd"),
    widget("settings/TTA_RealCUGAN", Kind::Bool, "false", "checkBox_TTA_RealCUGAN"),
    widget("settings/TileSize_RealCUGAN", Kind::Int, "0", "spinBox_TileSize_RealCUGAN"),
    widget("settings/RealCUGAN_ImageMultiGPU", Kind::Bool, "false", "checkBox_RealCUGAN_ImageMultiGPU"),
    widget("settings/RealCUGAN_ImageGPUIds", Kind::Text, "", "lineEdit_RealCUGAN_ImageGPUIds"),
    widget("settings/Version_Waifu2xNCNNVulkan", Kind::Int, "0", "comboBox_version_Waifu2xNCNNVulkan"),
    widget("settings/checkBox_TTA_RealsrNCNNVulkan", Kind::Bool, "false", "checkBox_TTA_RealsrNCNNVulkan"),
    widget("settings/comboBox_Model_RealsrNCNNVulkan", Kind::Int, "0", "comboBox_Model_RealsrNCNNVulkan"),
    widget("settings/spinBox_TileSize_RealsrNCNNVulkan", Kind::Int, "128", "spinBox_TileSize_RealsrNCNNVulkan"),
    widget("settings/TTA_Waifu2xCaffe", Kind::Bool, "false", "checkBox_TTA_Waifu2xCaffe"),
    widget("settings/Model_2D_Waifu2xCaffe", Kind::Int, "1", "comboBox_Model_2D_Waifu2xCaffe"),
    widget("settings/Model_3D_Waifu2xCaffe", Kind::Int, "0", "comboBox_Model_3D_Waifu2xCaffe"),
    widget("settings/ProcessMode_Waifu2xCaffe", Kind::Int, "0", "comboBox_ProcessMode_Waifu2xCaffe"),
    widget("settings/BatchSize_Waifu2xCaffe", Kind::Int, "0", "spinBox_BatchSize_Waifu2xCaffe"),
    widget("settings/GPUID_Waifu2xCaffe", Kind::Int, "0", "spinBox_GPUID_Waifu2xCaffe"),
    widget("settings/SplitSize_Waifu2xCaffe", Kind::Int, "128", "spinBox_SplitSize_Waifu2xCaffe"),
    widget("settings/checkBox_EnableMultiGPU_Waifu2xCaffe", Kind::Bool, "false", "checkBox_EnableMultiGPU_Waifu2xCaffe"),
    widget("settings/lineEdit_MultiGPUInfo_Waifu2xCaffe", Kind::Text, "0,1,128:", "lineEdit_MultiGPUInfo_Waifu2xCaffe"),
    hooked(member("settings/Available_GPUID_Waifu2xNCNNVulkan", Kind::List, "", "Available_GPUID"), Phase::After),
    widget("settings/CurrentGPUID_Waifu2xNCNNVulkan", Kind::Int, "0", "comboBox_GPUID"),
    hooked(member("settings/GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan", Kind::Variant, "", "GPUIDs_List_MultiGPU_Waifu2xNCNNVulkan"), Phase::After),
    widget("settings/checkBox_MultiGPU_Waifu2xNCNNVulkan", Kind::Bool, "false", "checkBox_MultiGPU_Waifu2xNCNNVulkan"),
    hooked(member("settings/Available_GPUID_Realsr_ncnn_vulkan", Kind::List, "", "Available_GPUID_Realsr_ncnn_vulkan"), Phase::After),
    widget("settings/comboBox_GPUID_RealsrNCNNVulkan", Kind::Int, "0", "comboBox_GPUID_RealsrNCNNVulkan"),
    hooked(member("settings/GPUIDs_List_MultiGPU_RealsrNcnnVulkan", Kind::Variant, "", "GPUIDs_List_MultiGPU_RealsrNcnnVulkan"), Phase::After),
    widget("settings/checkBox_MultiGPU_RealsrNcnnVulkan", Kind::Bool, "false", "checkBox_MultiGPU_RealsrNcnnVulkan"),
    hooked(member("settings/Available_ProcessorList_converter", Kind::List, "", "Available_ProcessorList_converter"), Phase::After),
    widget("settings/comboBox_TargetProcessor_converter", Kind::Int, "0", "comboBox_TargetProcessor_converter"),
    hooked(member("settings/GPUIDs_List_MultiGPU_Waifu2xConverter", Kind::Variant, "", "GPUIDs_List_MultiGPU_Waifu2xConverter"), Phase::After),
    widget("settings/checkBox_MultiGPU_Waifu2xConverter", Kind::Bool, "false", "checkBox_MultiGPU_Waifu2xConverter"),
    hooked(member("settings/Available_GPUID_srmd", Kind::List, "", "Available_GPUID_srmd"), Phase::After),
    widget("settings/comboBox_GPUID_srmd", Kind::Int, "0", "comboBox_GPUID_srmd"),
    hooked(member("settings/GPUIDs_List_MultiGPU_SrmdNcnnVulkan", Kind::Variant, "", "GPUIDs_List_MultiGPU_SrmdNcnnVulkan"), Phase::After),
    widget("settings/checkBox_MultiGPU_SrmdNCNNVulkan", Kind::Bool, "false", "checkBox_MultiGPU_SrmdNCNNVulkan"),
    widget("settings/ImageEXT", Kind::Text, "png:jpg:jpeg:tif:tiff:bmp", "Ext_image"),
    widget("settings/VideoEXT", Kind::Text, "mp4:3gp:avi:flv:mkv:mov:mpg:ogg:vob:webm:wmv", "Ext_video"),
    widget("settings/checkBox_SummaryPopup", Kind::Bool, "true", "checkBox_SummaryPopup"),
    widget("settings/checkBox_DisableResize_gif", Kind::Bool, "false", "checkBox_DisableResize_gif"),
    widget("settings/checkBox_AutoSkip_CustomRes", Kind::Bool, "false", "checkBox_AutoSkip_CustomRes"),
    widget("settings/checkBox_AlwaysPreProcessAlphaPNG", Kind::Bool, "false", "checkBox_AlwaysPreProcessAlphaPNG"),
    widget("settings/spinBox_ImageQualityLevel", Kind::Int, "100", "spinBox_ImageQualityLevel"),
    widget("settings/comboBox_ImageSaveFormat", Kind::Int, "0", "comboBox_ImageSaveFormat"),
    widget("settings/checkBox_KeepParentFolder", Kind::Bool, "false", "checkBox_KeepParentFolder"),
    widget("settings/checkBox_BanGitee", Kind::Bool, "false", "checkBox_BanGitee"),
    hooked(widget("settings/comboBox_UpdateChannel", Kind::Int, "0", "comboBox_UpdateChannel"), Phase::Instead),
    widget("settings/checkBox_MinimizeToTaskbar", Kind::Bool, "false", "checkBox_MinimizeToTaskbar"),
    widget("settings/checkBox_custres_isAll", Kind::Bool, "false", "checkBox_custres_isAll"),
    widget("settings/DelOriginal", Kind::Bool, "false", "checkBox_DelOriginal"),
    widget("settings/OptGIF", Kind::Bool, "false", "checkBox_OptGIF"),
    widget("settings/NFSound", Kind::Bool, "true", "checkBox_NfSound"),
    widget("settings/ReProFinFiles", Kind::Bool, "false", "checkBox_ReProcFinFiles"),
    widget("settings/ShowInterPro", Kind::Bool, "true", "checkBox_ShowInterPro"),
    widget("settings/UpdatePopup", Kind::Bool, "true", "checkBox_UpdatePopup"),
    widget("settings/FileListAutoScroll", Kind::Bool, "true", "checkBox_FileListAutoSlide"),
    widget("settings/AutoSaveSettings", Kind::Bool, "true", "checkBox_AutoSaveSettings"),
    widget("settings/AlwaysHideSettings", Kind::Bool, "false", "checkBox_AlwaysHideSettings"),
    widget("settings/AlwaysHideTextBrowser", Kind::Bool, "false", "checkBox_AlwaysHideTextBrowser"),
    widget("settings/ScanSubFolders", Kind::Bool, "true", "checkBox_ScanSubFolders"),
    widget("settings/InteractiveFileList", Kind::Bool, "false", "checkBox_FileList_Interactive"),
    widget("settings/RetryTimes", Kind::Int, "6", "spinBox_retry"),
    widget("settings/AutoDetectAlphaChannel", Kind::Bool, "true", "checkBox_AutoDetectAlphaChannel"),
    widget("settings/PromptWhenExit", Kind::Bool, "true", "checkBox_PromptWhenExit"),
    widget("settings/KeepVideoCache", Kind::Bool, "false", "checkBox_KeepVideoCache"),
    widget("settings/checkBox_ReplaceOriginalFile", Kind::Bool, "false", "checkBox_ReplaceOriginalFile"),
    member("settings/QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile", Kind::Bool, "false", "QAction_checkBox_MoveToRecycleBin_checkBox_ReplaceOriginalFile"),
    member("settings/QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal", Kind::Bool, "false", "QAction_checkBox_MoveToRecycleBin_checkBox_DelOriginal"),
    widget("settings/ProcessVideoBySegment", Kind::Bool, "true", "checkBox_ProcessVideoBySegment"),
    widget("settings/SegmentDuration", Kind::Int, "30", "spinBox_SegmentDuration"),
    widget("settings/AudioDenoise", Kind::Bool, "false", "checkBox_AudioDenoise"),
    widget("settings/AudioDenoiseLevel", Kind::Double, "0.2", "doubleSpinBox_AudioDenoiseLevel"),
    widget("settings/checkBox_PreProcessImage", Kind::Bool, "false", "checkBox_PreProcessImage"),
    widget("settings/TextBrowserFontSize", Kind::Int, "9", "spinBox_textbrowser_fontsize"),
    widget("settings/VideoSettingsIsEnabled", Kind::Bool, "false", "groupBox_video_settings"),
    widget("settings/EncoderVideo", Kind::Text, "libx264", "lineEdit_encoder_vid"),
    widget("settings/EncoderAudio", Kind::Text, "aac", "lineEdit_encoder_audio"),
    widget("settings/PixelFormat", Kind::Text, "yuv420p", "lineEdit_pixformat"),
    widget("settings/BitrateVideo", Kind::Int, "6000", "spinBox_bitrate_vid"),
    widget("settings/BitrateAudio", Kind::Int, "320", "spinBox_bitrate_audio"),
    widget("settings/ExtraCommandOutput", Kind::Text, "", "lineEdit_ExCommand_output"),
    widget("settings/BitrateVideo2mp4", Kind::Int, "2500", "spinBox_bitrate_vid_2mp4"),
    widget("settings/BitrateAudio2mp4", Kind::Int, "320", "spinBox_bitrate_audio_2mp4"),
    widget("settings/vcodecCopy", Kind::Bool, "false", "checkBox_vcodec_copy_2mp4"),
    widget("settings/acodecCopy", Kind::Bool, "false", "checkBox_acodec_copy_2mp4"),
    widget("settings/checkBox_IgnoreFrameRateMode", Kind::Bool, "false", "checkBox_IgnoreFrameRateMode"),
    widget("settings/ExtraCommand2mp4", Kind::Text, "", "lineEdit_ExCommand_2mp4"),
    widget("settings/OutPutPath", Kind::Text, "", "lineEdit_outputPath"),
    widget("settings/OutPutPathIsEnabled", Kind::Bool, "false", "checkBox_OutPath_isEnabled"),
    widget("settings/checkBox_OutPath_KeepOriginalFileName", Kind::Bool, "false", "checkBox_OutPath_KeepOriginalFileName"),
    widget("settings/checkBox_OutPath_Overwrite", Kind::Bool, "false", "checkBox_OutPath_Overwrite"),
    widget("settings/checkBox_AutoOpenOutputPath", Kind::Bool, "false", "checkBox_AutoOpenOutputPath"),
    widget("settings/spinBox_OpenCLCommandQueues_A4k", Kind::Int, "0", "spinBox_OpenCLCommandQueues_A4k"),
    widget("settings/checkBox_OpenCLParallelIO_A4k", Kind::Bool, "false", "checkBox_OpenCLParallelIO_A4k"),
    widget("settings/comboBox_GPGPUModel_A4k", Kind::Int, "0", "comboBox_GPGPUModel_A4k"),
    widget("settings/checkBox_HDNMode_Anime4k", Kind::Bool, "true", "checkBox_HDNMode_Anime4k"),
    widget("settings/checkBox_FastMode_Anime4K", Kind::Bool, "false", "checkBox_FastMode_Anime4K"),
    widget("settings/checkBox_ACNet_Anime4K", Kind::Bool, "false", "checkBox_ACNet_Anime4K"),
    widget("settings/checkBox_GPUMode_Anime4K", Kind::Bool, "false", "checkBox_GPUMode_Anime4K"),
    widget("settings/spinBox_Passes_Anime4K", Kind::Int, "2", "spinBox_Passes_Anime4K"),
    widget("settings/spinBox_PushColorCount_Anime4K", Kind::Int, "2", "spinBox_PushColorCount_Anime4K"),
    widget("settings/doubleSpinBox_PushColorStrength_Anime4K", Kind::Double, "0.3", "doubleSpinBox_PushColorStrength_Anime4K"),
    widget("settings/doubleSpinBox_PushGradientStrength_Anime4K", Kind::Double, "1", "doubleSpinBox_PushGradientStrength_Anime4K"),
    widget("settings/checkBox_SpecifyGPU_Anime4k", Kind::Bool, "false", "checkBox_SpecifyGPU_Anime4k"),
    widget("settings/lineEdit_GPUs_Anime4k", Kind::Text, "0,0:", "lineEdit_GPUs_Anime4k"),
    widget("settings/checkBox_EnablePreProcessing_Anime4k", Kind::Bool, "true", "checkBox_EnablePreProcessing_Anime4k"),
    widget("settings/checkBox_MedianBlur_Pre_Anime4k", Kind::Bool, "false", "checkBox_MedianBlur_Pre_Anime4k"),
    widget("settings/checkBox_MeanBlur_Pre_Anime4k", Kind::Bool, "false", "checkBox_MeanBlur_Pre_Anime4k"),
    widget("settings/checkBox_CASSharping_Pre_Anime4k", Kind::Bool, "true", "checkBox_CASSharping_Pre_Anime4k"),
    widget("settings/checkBox_GaussianBlurWeak_Pre_Anime4k", Kind::Bool, "false", "checkBox_GaussianBlurWeak_Pre_Anime4k"),
    widget("settings/checkBox_GaussianBlur_Pre_Anime4k", Kind::Bool, "false", "checkBox_GaussianBlur_Pre_Anime4k"),
    widget("settings/checkBox_BilateralFilter_Pre_Anime4k", Kind::Bool, "false", "checkBox_BilateralFilter_Pre_Anime4k"),
    widget("settings/checkBox_BilateralFilterFaster_Pre_Anime4k", Kind::Bool, "false", "checkBox_BilateralFilterFaster_Pre_Anime4k"),
    widget("settings/checkBox_EnablePostProcessing_Anime4k", Kind::Bool, "true", "checkBox_EnablePostProcessing_Anime4k"),
    widget("settings/checkBox_MedianBlur_Post_Anime4k", Kind::Bool, "false", "checkBox_MedianBlur_Post_Anime4k"),
    widget("settings/checkBox_MeanBlur_Post_Anime4k", Kind::Bool, "false", "checkBox_MeanBlur_Post_Anime4k"),
    widget("settings/checkBox_CASSharping_Post_Anime4k", Kind::Bool, "false", "checkBox_CASSharping_Post_Anime4k"),
    widget("settings/checkBox_GaussianBlurWeak_Post_Anime4k", Kind::Bool, "true", "checkBox_GaussianBlurWeak_Post_Anime4k"),
    widget("settings/checkBox_GaussianBlur_Post_Anime4k", Kind::Bool, "false", "checkBox_GaussianBlur_Post_Anime4k"),
    widget("settings/checkBox_BilateralFilter_Post_Anime4k", Kind::Bool, "true", "checkBox_BilateralFilter_Post_Anime4k"),
    widget("settings/checkBox_BilateralFilterFaster_Post_Anime4k", Kind::Bool, "false", "checkBox_BilateralFilterFaster_Post_Anime4k"),
    mirrored_widget("settings/checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW", Kind::Bool, "false", "checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW", "isCompatible_Waifu2x_NCNN_Vulkan_NEW"),
    mirrored_widget("settings/checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P", Kind::Bool, "false", "checkBox_isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P", "isCompatible_Waifu2x_NCNN_Vulkan_NEW_FP16P"),
    mirrored_widget("settings/checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD", Kind::Bool, "false", "checkBox_isCompatible_Waifu2x_NCNN_Vulkan_OLD", "isCompatible_Waifu2x_NCNN_Vulkan_OLD"),
    mirrored_widget("settings/checkBox_isCompatible_Waifu2x_Converter", Kind::Bool, "false", "checkBox_isCompatible_Waifu2x_Converter", "isCompatible_Waifu2x_Converter"),
    mirrored_widget("settings/checkBox_isCompatible_SRMD_NCNN_Vulkan", Kind::Bool, "false", "checkBox_isCompatible_SRMD_NCNN_Vulkan", "isCompatible_SRMD_NCNN_Vulkan"),
    mirrored_widget("settings/checkBox_isCompatible_SRMD_CUDA", Kind::Bool, "false", "checkBox_isCompatible_SRMD_CUDA", "isCompatible_SRMD_CUDA"),
    mirrored_widget("settings/checkBox_isCompatible_Anime4k_CPU", Kind::Bool, "false", "checkBox_isCompatible_Anime4k_CPU", "isCompatible_Anime4k_CPU"),
    mirrored_widget("settings/checkBox_isCompatible_Anime4k_GPU", Kind::Bool, "false", "checkBox_isCompatible_Anime4k_GPU", "isCompatible_Anime4k_GPU"),
    mirrored_widget("settings/checkBox_isCompatible_FFmpeg", Kind::Bool, "false", "checkBox_isCompatible_FFmpeg", "isCompatible_FFmpeg"),
    mirrored_widget("settings/checkBox_isCompatible_FFprobe", Kind::Bool, "false", "checkBox_isCompatible_FFprobe", "isCompatible_FFprobe"),
    mirrored_widget("settings/checkBox_isCompatible_ImageMagick", Kind::Bool, "false", "checkBox_isCompatible_ImageMagick", "isCompatible_ImageMagick"),
    mirrored_widget("settings/checkBox_isCompatible_Gifsicle", Kind::Bool, "false", "checkBox_isCompatible_Gifsicle", "isCompatible_Gifsicle"),
    mirrored_widget("settings/checkBox_isCompatible_SoX", Kind::Bool, "false", "checkBox_isCompatible_SoX", "isCompatible_SoX"),
    mirrored_widget("settings/checkBox_isCompatible_Waifu2x_Caffe_CPU", Kind::Bool, "false", "checkBox_isCompatible_Waifu2x_Caffe_CPU", "isCompatible_Waifu2x_Caffe_CPU"),
    mirrored_widget("settings/checkBox_isCompatible_Waifu2x_Caffe_GPU", Kind::Bool, "false", "checkBox_isCompatible_Waifu2x_Caffe_GPU", "isCompatible_Waifu2x_Caffe_GPU"),
    mirrored_widget("settings/checkBox_isCompatible_Waifu2x_Caffe_cuDNN", Kind::Bool, "false", "checkBox_isCompatible_Waifu2x_Caffe_cuDNN", "isCompatible_Waifu2x_Caffe_cuDNN"),
    mirrored_widget("settings/checkBox_isCompatible_Realsr_NCNN_Vulkan", Kind::Bool, "false", "checkBox_isCompatible_Realsr_NCNN_Vulkan", "isCompatible_Realsr_NCNN_Vulkan"),
    mirrored_widget("settings/checkBox_isCompatible_RifeNcnnVulkan", Kind::Bool, "false", "checkBox_isCompatible_RifeNcnnVulkan", "isCompatible_RifeNcnnVulkan"),
    mirrored_widget("settings/checkBox_isCompatible_CainNcnnVulkan", Kind::Bool, "false", "checkBox_isCompatible_CainNcnnVulkan", "isCompatible_CainNcnnVulkan"),
    mirrored_widget("settings/checkBox_isCompatible_DainNcnnVulkan", Kind::Bool, "false", "checkBox_isCompatible_DainNcnnVulkan", "isCompatible_DainNcnnVulkan"),
    widget("settings/checkBox_VfiAfterScale_VFI", Kind::Bool, "false", "checkBox_VfiAfterScale_VFI"),
    widget("settings/checkBox_MultiThread_VFI", Kind::Bool, "false", "checkBox_MultiThread_VFI"),
    widget("settings/checkBox_AutoAdjustNumOfThreads_VFI", Kind::Bool, "false", "checkBox_AutoAdjustNumOfThreads_VFI"),
    widget("settings/checkBox_FrameInterpolationOnly_Video", Kind::Bool, "false", "checkBox_FrameInterpolationOnly_Video"),
    widget("settings/groupBox_FrameInterpolation", Kind::Bool, "false", "groupBox_FrameInterpolation"),
    widget("settings/checkBox_MultiGPU_VFI", Kind::Bool, "false", "checkBox_MultiGPU_VFI"),
    widget("settings/checkBox_TTA_VFI", Kind::Bool, "false", "checkBox_TTA_VFI"),
    widget("settings/checkBox_UHD_VFI", Kind::Bool, "false", "checkBox_UHD_VFI"),
    widget("settings/comboBox_Model_VFI", Kind::Int, "5", "comboBox_Model_VFI"),
    option_bounded(widget("settings/comboBox_Model_IFRNet", Kind::Int, "1", "comboBox_Model_IFRNet")),
    hooked(member("settings/Available_GPUID_FrameInterpolation", Kind::List, "", "Available_GPUID_FrameInterpolation"), Phase::After),
    widget("settings/comboBox_GPUID_VFI", Kind::Int, "0", "comboBox_GPUID_VFI"),
    widget("settings/lineEdit_MultiGPU_IDs_VFI", Kind::Text, "", "lineEdit_MultiGPU_IDs_VFI"),
    widget("settings/spinBox_NumOfThreads_VFI", Kind::Int, "0", "spinBox_NumOfThreads_VFI"),
    hooked(widget("settings/comboBox_Engine_VFI", Kind::Int, "0", "comboBox_Engine_VFI"), Phase::Before),
    widget("settings/spinBox_MultipleOfFPS_VFI", Kind::Int, "0", "spinBox_MultipleOfFPS_VFI"),
    widget("settings/spinBox_TileSize_VFI", Kind::Int, "0", "spinBox_TileSize_VFI"),
    widget("settings/Language", Kind::Int, "0", "comboBox_language"),
    deferred_widget("settings/ImageDenoiseLevel", Kind::Int, "2", "spinBox_DenoiseLevel_image"),
    deferred_widget("settings/GIFDenoiseLevel", Kind::Int, "2", "spinBox_DenoiseLevel_gif"),
    deferred_widget("settings/VideoDenoiseLevel", Kind::Int, "2", "spinBox_DenoiseLevel_video"),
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

/// Describes every key and its UI binding as data, so the UI applies values by
/// object name instead of naming keys itself.
pub fn bindings() -> Vec<Json> {
    SETTINGS.iter().map(binding).collect()
}

fn binding(setting: &Setting) -> Json {
    let mut row = Map::new();
    row.insert("key".to_owned(), Json::from(setting.key));
    row.insert("kind".to_owned(), Json::from(setting.kind.name()));
    row.insert("phase".to_owned(), Json::from(setting.phase.name()));
    row.insert("apply".to_owned(), Json::from(!setting.output_only));
    row.insert("deferred".to_owned(), Json::from(setting.deferred));
    match setting.target {
        Target::Widget(name) => {
            row.insert("widget".to_owned(), Json::from(name));
        }
        Target::WidgetAndMember(name, member) => {
            row.insert("widget".to_owned(), Json::from(name));
            row.insert("member".to_owned(), Json::from(member));
        }
        Target::Member(name) => {
            row.insert("member".to_owned(), Json::from(name));
        }
    }
    Json::Object(row)
}

/// Keeps a bounded index inside the option count the UI reported for its
/// widget: an index that list cannot hold keeps the design default.
pub fn clamp(values: &mut Values, option_counts: &HashMap<String, u32>) {
    for &setting in SETTINGS {
        if !setting.bounded {
            continue;
        }
        let Some(count) = widget_name(setting.target).and_then(|name| option_counts.get(name))
        else {
            continue;
        };
        let valid = match values.get(setting.key) {
            Some(Value::Text(text)) => text
                .trim()
                .parse::<i64>()
                .is_ok_and(|index| (0..i64::from(*count)).contains(&index)),
            _ => false,
        };
        if !valid {
            values.insert(setting.key.to_owned(), fallback(setting));
        }
    }
}

pub fn spec(key: &str) -> Option<Setting> {
    let key = key.strip_prefix('/').unwrap_or(key);
    SETTINGS.iter().copied().find(|setting| setting.key == key)
}

/// Builds the whole document from the file, filling missing or ill-typed keys
/// with their design default and keeping unknown keys as stored.
pub fn decode(ini: &IniMap) -> Values {
    let mut values = Values::new();
    for &setting in SETTINGS {
        values.insert(setting.key.to_owned(), fallback(setting));
    }
    for (key, value) in ini {
        let parsed = match spec(key) {
            Some(setting) => known_value(setting.kind, value),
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
            .get(setting.key)
            .and_then(|value| checked_value(setting.kind, value))
            .unwrap_or_else(|| fallback(setting));
        ini.insert(setting.key.to_owned(), to_ini(&value));
    }
    for (key, value) in &owned {
        if spec(key).is_none() && !reserved(key) {
            ini.insert((*key).to_owned(), to_ini(value));
        }
    }
    ini
}

fn fallback(setting: Setting) -> Value {
    match setting.kind {
        Kind::List => Value::List(Vec::new()),
        Kind::Variant => Value::Variant(Vec::new()),
        _ => Value::Text(setting.default.to_owned()),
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
            .map(|setting| (setting.key.to_owned(), sample(setting.kind)))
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

    #[test]
    fn every_key_has_one_binding_and_every_target_is_distinct() {
        assert_eq!(bindings().len(), SETTINGS.len());
        let mut keys = std::collections::HashSet::new();
        let mut widgets = std::collections::HashSet::new();
        let mut members = std::collections::HashSet::new();
        for setting in SETTINGS {
            assert!(keys.insert(setting.key), "duplicate key {}", setting.key);
            assert!(!setting.key.is_empty());
            match setting.target {
                Target::Widget(widget) => assert!(widgets.insert(widget), "duplicate {widget}"),
                Target::WidgetAndMember(widget, member) => {
                    assert!(widgets.insert(widget), "duplicate {widget}");
                    assert!(members.insert(member), "duplicate {member}");
                }
                Target::Member(member) => assert!(members.insert(member), "duplicate {member}"),
            }
        }
        assert_eq!(keys.len(), SETTINGS.len());
        assert!(!widgets.is_empty() && !members.is_empty());
    }

    #[test]
    fn bindings_describe_each_key_as_the_ui_applies_it() {
        let rows = bindings();
        assert_eq!(rows.len(), SETTINGS.len());
        for (row, setting) in rows.iter().zip(SETTINGS) {
            let row = row.as_object().unwrap();
            assert_eq!(row["key"], serde_json::json!(setting.key));
            assert_eq!(row["kind"], serde_json::json!(setting.kind.name()));
            assert_eq!(row["phase"], serde_json::json!(setting.phase.name()));
            assert_eq!(row["deferred"], serde_json::json!(setting.deferred));
            assert_eq!(row["apply"], serde_json::json!(!setting.output_only));
            assert!(row.contains_key("widget") || row.contains_key("member"));
            assert!(row
                .values()
                .all(|value| value.is_string() || value.is_boolean()));
        }
    }

    #[test]
    fn bounded_indices_stay_inside_the_reported_option_list() {
        let mut counts = HashMap::new();
        counts.insert("comboBox_Model_IFRNet".to_owned(), 6);
        let mut values = Values::new();
        values.insert(
            "settings/comboBox_Model_IFRNet".to_owned(),
            Value::Text("4".to_owned()),
        );

        let mut inside = values.clone();
        clamp(&mut inside, &counts);
        assert_eq!(
            inside["settings/comboBox_Model_IFRNet"],
            values["settings/comboBox_Model_IFRNet"]
        );

        for stored in ["6", "-1", "9", ""] {
            let mut outside = values.clone();
            outside.insert(
                "settings/comboBox_Model_IFRNet".to_owned(),
                Value::Text(stored.to_owned()),
            );
            clamp(&mut outside, &counts);
            assert_eq!(
                outside["settings/comboBox_Model_IFRNet"],
                Value::Text("1".to_owned()),
                "stored {stored}"
            );
        }

        // Without a reported count there is nothing to hold the index against.
        let mut unreported = values.clone();
        clamp(&mut unreported, &HashMap::new());
        assert_eq!(
            unreported["settings/comboBox_Model_IFRNet"],
            values["settings/comboBox_Model_IFRNet"]
        );
    }
}
