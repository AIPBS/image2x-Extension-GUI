//! Requests for non-model image operations.
use serde::Deserialize;

/// Image operations received from the presentation layer.
#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum ImageMediaRequest {
    FinishStill {
        #[serde(flatten)]
        request: crate::image::image_still::FinishStill,
    },
    Inspect {
        input_path: String,
    },
    CheckAlphaLoss {
        original_path: String,
        output_path: String,
    },
    StillAlphaRetry {
        original_path: String,
        output_path: String,
        enabled: bool,
        reprocessing: bool,
    },
    StillResizePlan {
        input_path: String,
        requested_scale: i32,
        actual_scale: i32,
        custom: bool,
        width: i32,
        height: i32,
    },
    Preprocess {
        input_path: String,
        directory: Option<String>,
        alpha: bool,
        enabled: bool,
    },
    Resize {
        input_path: String,
        output_path: String,
        width: u32,
        height: u32,
        aspect: String,
    },
    ResizeFolder {
        directory: String,
        width: u32,
        height: u32,
        aspect: String,
    },
    Encode {
        input_path: String,
        output_path: String,
        format: String,
        quality: u32,
    },
    Save {
        original_path: String,
        input_path: String,
        format: String,
        quality: u32,
        auto_alpha: bool,
        scale_label: String,
        denoise: Option<i32>,
    },
    PrepareOutput {
        original_path: String,
        input_path: String,
        output_path: String,
        format: String,
        quality: u32,
        auto_alpha: bool,
        scale_label: String,
        denoise: Option<i32>,
    },
    Publish {
        input_path: String,
        output_path: String,
        original_path: String,
    },
}
