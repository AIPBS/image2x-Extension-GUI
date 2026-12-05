// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Pre-start runtime preflight.
//!
//! The Qt owner supplies only the facts it alone can read (table rows, selector
//! indexes, capability list). This module resolves the selector identity, applies
//! the capability gates and composes the exact install guidance shown on failure.

use std::path::{Path, PathBuf};

use serde::Deserialize;
use serde_json::{json, Value};

use super::engine_identity::{self, Workload};
use super::paths as runtime_paths;
use super::{interpolation_available, manifest::model_records, runtime_records};

/// Engines that resolve their model without a model record selection.
const ANIMATION_MODEL_EXEMPT: [&str; 5] = [
    "realcugan-ncnn-vulkan",
    "waifu2x-converter",
    "anime4k",
    "waifu2x-caffe",
    "srmd-cuda",
];

/// Engines whose jobs resolve their model outside the model record table.
const IMAGE_MODEL_EXEMPT: [&str; 2] = ["waifu2x-caffe", "srmd-cuda"];

const ANIME_MODELS: [&str; 6] = [
    "realesr-animevideov3-x2",
    "realesr-animevideov3-x3",
    "realesr-animevideov3-x4",
    "realesrgan-x4plus-anime",
    "RealESRGANv2-animevideo-xsx2",
    "RealESRGANv2-animevideo-xsx4",
];

const PHOTO_MODELS: [&str; 3] = [
    "realesrgan-x4plus",
    "realesr-general-x4v3",
    "realesr-general-wdn-x4v3",
];

/// Selector state shared by the still-image and video preflight paths.
#[derive(Debug, Default, Deserialize)]
pub struct Selection {
    #[serde(default)]
    pub engine_index: i64,
    #[serde(default)]
    pub waifu2x_variant: i64,
    #[serde(default)]
    pub waifu2x_style: i64,
    #[serde(default)]
    pub realsr_model: i64,
    #[serde(default)]
    pub realesrgan_style: i64,
    #[serde(default)]
    pub realesrgan_2d: i64,
    #[serde(default)]
    pub realesrgan_3d: i64,
    #[serde(default)]
    pub realesrgan_2d_text: String,
    #[serde(default)]
    pub realesrgan_3d_text: String,
    #[serde(default)]
    pub realcugan_variant: i64,
    #[serde(default)]
    pub realcugan_variant_text: String,
    #[serde(default)]
    pub realcugan_scale: i64,
    #[serde(default)]
    pub realcugan_denoise: String,
}

#[derive(Debug, Default, Deserialize)]
pub struct GifRow {
    #[serde(default)]
    pub path: String,
    #[serde(default)]
    pub run: bool,
}

#[derive(Debug, Default, Deserialize)]
pub struct GifFacts {
    /// The video validation applies each row's run flag.
    #[serde(default)]
    pub enabled: bool,
    #[serde(default)]
    pub rows: Vec<GifRow>,
    #[serde(default)]
    pub settings_resolved: bool,
    #[serde(default)]
    pub engine: String,
    #[serde(default)]
    pub model: String,
}

/// The animation rows that will run, split by the capability each one needs.
#[derive(Debug, Default, PartialEq)]
struct GifClassification {
    scheduled: bool,
    has_gif: bool,
    has_apng: bool,
    unsupported: bool,
}

impl GifFacts {
    fn classify(&self) -> GifClassification {
        let mut classification = GifClassification::default();
        for row in &self.rows {
            if self.enabled && !row.run {
                continue;
            }
            classification.scheduled = true;
            match Path::new(&row.path)
                .extension()
                .and_then(|extension| extension.to_str())
                .map(str::to_ascii_lowercase)
                .as_deref()
            {
                Some("gif") => classification.has_gif = true,
                Some("apng") => classification.has_apng = true,
                _ => classification.unsupported = true,
            }
        }
        classification
    }
}

#[derive(Debug, Default, Deserialize)]
pub struct VideoFacts {
    #[serde(default)]
    pub enabled: bool,
    #[serde(default)]
    pub interpolation_enabled: bool,
    #[serde(default)]
    pub interpolation_only: bool,
    #[serde(default)]
    pub interpolation_engine: String,
    #[serde(default)]
    pub interpolation_model: String,
    #[serde(default)]
    pub selection: Selection,
}

#[derive(Debug, Default, Deserialize)]
pub struct ImageFacts {
    #[serde(default)]
    pub has_still: bool,
    #[serde(default)]
    pub selection: Selection,
}

#[derive(Debug, Default, Deserialize)]
pub struct PreflightRequest {
    #[serde(default)]
    pub capabilities: Vec<String>,
    #[serde(default)]
    pub has_runtime_records: bool,
    #[serde(default)]
    pub has_model_records: bool,
    #[serde(default)]
    pub snapshot_ready: bool,
    #[serde(default)]
    pub gif: GifFacts,
    #[serde(default)]
    pub video: VideoFacts,
    /// Absent when the owner has not inspected the image rows yet.
    #[serde(default)]
    pub image: Option<ImageFacts>,
}

struct RuntimeFacts {
    records: Vec<super::RuntimeRecord>,
    models: Vec<super::manifest::ModelRecord>,
    capabilities: Vec<String>,
}

impl RuntimeFacts {
    fn available(&self, engine: &str) -> bool {
        self.records
            .iter()
            .find(|record| record.engine == engine)
            .is_some_and(|record| record.available)
    }

    fn missing(&self, engine: &str) -> Vec<PathBuf> {
        self.records
            .iter()
            .find(|record| record.engine == engine)
            .map(|record| record.missing.clone())
            .unwrap_or_default()
    }

    fn model_available(&self, model: &str) -> bool {
        self.models
            .iter()
            .any(|record| record.name == model && record.available)
    }

    fn capability(&self, name: &str) -> bool {
        self.capabilities.iter().any(|value| value == name)
    }
}

fn deny(title: &str, message: impl Into<String>) -> Value {
    json!({"allowed": false, "title": title, "message": message.into()})
}

fn allowed(image_required: bool) -> Value {
    json!({"allowed": true, "image_required": image_required})
}

fn render_paths(paths: &[PathBuf]) -> String {
    paths
        .iter()
        .map(|path| path.to_string_lossy().into_owned())
        .collect::<Vec<_>>()
        .join("\n")
}

fn selector_index(index: i64) -> Option<usize> {
    usize::try_from(index).ok()
}

fn waifu2x_model(selection: &Selection) -> String {
    if selection.waifu2x_variant == 1 {
        "waifu2x-cunet".into()
    } else if selection.waifu2x_style == 0 {
        "waifu2x-upconv-anime".into()
    } else {
        "waifu2x-upconv-photo".into()
    }
}

fn realsr_model(selection: &Selection) -> String {
    if selection.realsr_model == 0 {
        "realsr-df2k-jpeg".into()
    } else {
        "realsr-df2k".into()
    }
}

fn video_model(selection: &Selection, selected: i64) -> String {
    match selected {
        0 => waifu2x_model(selection),
        1 => "models_rgb".into(),
        2 => "anime4k".into(),
        3 => "srmd".into(),
        4 => "caffe".into(),
        5 => realsr_model(selection),
        6 => "srmd-cuda".into(),
        7 => {
            if selection.realesrgan_style == 0 {
                selection.realesrgan_2d_text.clone()
            } else {
                selection.realesrgan_3d_text.clone()
            }
        }
        8 => {
            if (0..=2).contains(&selection.realcugan_variant) {
                selection.realcugan_variant_text.clone()
            } else {
                String::new()
            }
        }
        _ => String::new(),
    }
}

fn image_model(selection: &Selection, selected: i64) -> String {
    match selected {
        0 => waifu2x_model(selection),
        2 => "srmd".into(),
        5 => realsr_model(selection),
        7 => {
            let anime = selection.realesrgan_style == 0;
            let models: &[&str] = if anime { &ANIME_MODELS } else { &PHOTO_MODELS };
            let index = if anime {
                selection.realesrgan_2d
            } else {
                selection.realesrgan_3d
            };
            selector_index(index)
                .and_then(|index| models.get(index))
                .map(|model| (*model).to_owned())
                .unwrap_or_default()
        }
        8 => format!(
            "realcugan-{}-up{}x-{}",
            selection
                .realcugan_variant_text
                .get(7..)
                .unwrap_or_default(),
            selection.realcugan_scale,
            selection.realcugan_denoise
        ),
        _ => String::new(),
    }
}

/// Install guidance for engines that cannot be installed automatically.
pub fn guidance(application: &Path, engine: &str, snapshot_ready: bool) -> String {
    match engine {
        "srmd-cuda" => {
            if !snapshot_ready {
                return "SRMD-CUDA runtime discovery is unavailable. Refresh engine availability and try again.".into();
            }
            match runtime_paths::layout(application, "srmd-cuda", None) {
                Ok(layout) => format!(
                    "Place your independently obtained Linux executable at:\n{}\n\n\
                     Place the model files in:\n{}\n\n\
                     Use sr_x2.acc, sr_x3.acc or sr_x4.acc for denoising, and \
                     srnf_x2.acc, srnf_x3.acc or srnf_x4.acc when denoising is disabled, \
                     as needed for the selected scale. Make the executable executable. \
                     Compatible CUDA, cuDNN and any shared libraries used by your executable are required. \
                     Then select Refresh engine availability and choose [BETA] srmd-cuda.",
                    layout.directory.join("sr-cuda").display(),
                    layout.directory.join("model").display()
                ),
                Err(_) => "SRMD-CUDA runtime discovery is unavailable. Refresh engine availability and try again.".into(),
            }
        }
        "waifu2x-caffe" => "Use Install optional Caffe runtime on the Compatibility tab. Compatible CUDA and cuDNN libraries are required; a source build also needs the Caffe build dependencies.".into(),
        "anime4k" | "waifu2x-converter" => {
            "Use Install or update distributable components on the Compatibility tab.".into()
        }
        _ => String::new(),
    }
}

/// Resolve every capability gate and return either `allowed` or the failure text.
pub fn run(application: &Path, request: PreflightRequest) -> Value {
    let facts = RuntimeFacts {
        records: runtime_records(application),
        models: model_records(application),
        capabilities: request.capabilities,
    };
    let guidance_for = |engine: &str| guidance(application, engine, request.snapshot_ready);
    let gif = request.gif.classify();

    let unsupported_gif = gif.unsupported || (gif.scheduled && !request.gif.settings_resolved);
    if unsupported_gif {
        return deny(
            "Unsupported Linux workload",
            "The selected animation engine is unavailable on Linux.",
        );
    }
    if !request.has_runtime_records {
        return deny(
            "Runtime discovery unavailable",
            "The Rust runtime discovery service is not ready. Wait for runtime discovery to finish and try again.",
        );
    }

    if gif.scheduled {
        let engine = request.gif.engine.as_str();
        let model = request.gif.model.as_str();
        let exempt = ANIMATION_MODEL_EXEMPT.contains(&engine);
        if (gif.has_gif && !facts.capability("process_gif"))
            || (gif.has_apng && !facts.capability("process_apng"))
            || !facts.available(engine)
            || (!exempt && (!request.has_model_records || !facts.model_available(model)))
        {
            let mut message = format!(
                "The Rust animation backend, selected runtime or model is unavailable: {engine} / {model}"
            );
            if !facts.available(engine) {
                let guidance = guidance_for(engine);
                if !guidance.is_empty() {
                    message.push_str("\n\n");
                    message.push_str(&guidance);
                }
            }
            return deny("Linux runtime missing", message);
        }
    }

    if request.video.enabled
        && (request.video.interpolation_enabled || request.video.interpolation_only)
    {
        let engine = request.video.interpolation_engine.as_str();
        let model = request.video.interpolation_model.as_str();
        let runtime = interpolation_available(application, engine, model);
        if !facts.capability("process_video_interpolation") || runtime.is_err() {
            let mut message = format!(
                "The Rust interpolation backend, selected runtime or model is unavailable: {engine} / {model}"
            );
            if let Err(diagnostic) = runtime {
                if !diagnostic.is_empty() {
                    message.push('\n');
                    message.push_str(&diagnostic);
                }
            }
            return deny("Linux runtime missing", message);
        }
    }

    if request.video.enabled && !request.video.interpolation_only {
        let selected = request.video.selection.engine_index;
        let engine = selector_index(selected)
            .and_then(|index| engine_identity::select(Workload::Video, index))
            .map(|selector| selector.engine)
            .unwrap_or_default();
        let model = video_model(&request.video.selection, selected);
        if engine.is_empty() || model.is_empty() {
            return deny(
                "Unsupported Linux workload",
                "The selected video engine or model is unavailable on Linux.",
            );
        }
        let capability = if matches!(selected, 0 | 1 | 2 | 3 | 4 | 6) {
            "video_upscale"
        } else {
            "process_video_real"
        };
        let model_exempt = matches!(selected, 1 | 2 | 4 | 6 | 8);
        if !facts.capability(capability)
            || !facts.available(engine)
            || (!model_exempt && (!request.has_model_records || !facts.model_available(&model)))
        {
            let mut message = format!(
                "The Rust video backend, selected runtime or model is unavailable: {engine} / {model}"
            );
            if !facts.available(engine) {
                let guidance = guidance_for(engine);
                if !guidance.is_empty() {
                    message.push_str("\n\n");
                    message.push_str(&guidance);
                }
            }
            return deny("Linux runtime missing", message);
        }
    }

    let Some(image) = request.image else {
        return allowed(true);
    };
    if !image.has_still {
        return allowed(false);
    }

    let selected = image.selection.engine_index;
    if matches!(selected, 1 | 3) {
        let engine = if selected == 1 {
            "waifu2x-converter"
        } else {
            "anime4k"
        };
        if facts.capability("anime4k_still") && facts.available(engine) {
            return allowed(false);
        }
        let mut message =
            format!("The selected Linux image runtime or backend is unavailable: {engine}");
        if !facts.available(engine) {
            message.push_str("\n\n");
            message.push_str(&guidance_for(engine));
        }
        return deny("Linux runtime missing", message);
    }

    let Some(engine) = selector_index(selected)
        .and_then(|index| engine_identity::select(Workload::Image, index))
        .map(|selector| selector.engine)
    else {
        return deny(
            "Unavailable Linux engine",
            "The selected image engine is not packaged for Linux yet.",
        );
    };
    let model = image_model(&image.selection, selected);
    let local = IMAGE_MODEL_EXEMPT.contains(&engine);
    if !local && !request.has_model_records {
        return deny(
            "Linux runtime missing",
            "Rust model discovery is not ready. Wait for discovery to finish and try again.",
        );
    }
    if !facts.available(engine) {
        let missing = render_paths(&facts.missing(engine));
        let message = if engine == "waifu2x-ncnn-vulkan" {
            let install = if request.snapshot_ready {
                runtime_paths::layout(application, engine, None)
                    .map(|layout| layout.install_instruction)
                    .unwrap_or_default()
            } else {
                String::new()
            };
            format!("The Linux waifu2x runtime is not installed. Run:\n{install}\n\nMissing:\n{missing}")
        } else {
            let mut message = format!("The Linux {engine} runtime is missing:\n{missing}");
            let guidance = guidance_for(engine);
            if !guidance.is_empty() {
                message.push_str("\n\n");
                message.push_str(&guidance);
            }
            message
        };
        return deny("Linux runtime missing", message);
    }
    if !local && !facts.model_available(&model) {
        return deny(
            "Linux runtime missing",
            format!("The selected Linux model is unavailable: {model}"),
        );
    }
    allowed(false)
}

#[cfg(test)]
mod tests {
    use super::{
        image_model, run, video_model, GifFacts, GifRow, ImageFacts, PreflightRequest, Selection,
    };
    use serde_json::json;
    use std::os::unix::fs::PermissionsExt;
    use std::path::{Path, PathBuf};

    fn directory(name: &str) -> PathBuf {
        let path =
            std::env::temp_dir().join(format!("image2x-preflight-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir_all(&path).expect("temporary application directory");
        path
    }

    fn selection(engine_index: i64) -> Selection {
        Selection {
            engine_index,
            ..Selection::default()
        }
    }

    fn request(selection: Selection) -> PreflightRequest {
        PreflightRequest {
            has_runtime_records: true,
            has_model_records: true,
            image: Some(ImageFacts {
                has_still: true,
                selection,
            }),
            ..PreflightRequest::default()
        }
    }

    fn install_waifu2x(application: &Path) {
        let engine = application
            .join("dependencies/distributable")
            .join("waifu2x-ncnn-vulkan");
        for model in [
            "models-cunet",
            "models-upconv_7_anime_style_art_rgb",
            "models-upconv_7_photo",
        ] {
            std::fs::create_dir_all(engine.join(model)).expect("model directory");
        }
        let executable = engine.join("waifu2x-ncnn-vulkan");
        std::fs::write(&executable, b"engine").expect("executable file");
        std::fs::set_permissions(&executable, std::fs::Permissions::from_mode(0o755))
            .expect("executable permission");
    }

    #[test]
    fn unsupported_animation_workload_is_reported_first() {
        let application = Path::new("/does/not/exist/image2x");
        let mut preflight = request(selection(0));
        preflight.has_runtime_records = false;
        preflight.gif.rows = vec![GifRow {
            path: "/media/clip.webp".into(),
            run: true,
        }];
        let data = run(application, preflight);
        assert_eq!(data["allowed"], json!(false));
        assert_eq!(data["title"], json!("Unsupported Linux workload"));
        assert_eq!(
            data["message"],
            json!("The selected animation engine is unavailable on Linux.")
        );
    }

    #[test]
    fn runtime_discovery_gate_precedes_the_selector_checks() {
        let application = Path::new("/does/not/exist/image2x");
        let mut preflight = request(selection(9));
        preflight.has_runtime_records = false;
        preflight.gif.rows = vec![GifRow {
            path: "/media/clip.gif".into(),
            run: true,
        }];
        preflight.gif.settings_resolved = true;
        let data = run(application, preflight);
        assert_eq!(data["title"], json!("Runtime discovery unavailable"));
    }

    #[test]
    fn unknown_image_selector_is_rejected() {
        let application = Path::new("/does/not/exist/image2x");
        let data = run(application, request(selection(9)));
        assert_eq!(data["allowed"], json!(false));
        assert_eq!(data["title"], json!("Unavailable Linux engine"));
        assert_eq!(
            data["message"],
            json!("The selected image engine is not packaged for Linux yet.")
        );
    }

    #[test]
    fn missing_waifu2x_runtime_reports_install_and_missing_files() {
        let application = Path::new("/does/not/exist/image2x");
        let data = run(application, request(selection(0)));
        assert_eq!(data["allowed"], json!(false));
        assert_eq!(data["title"], json!("Linux runtime missing"));
        let message = data["message"].as_str().expect("failure message");
        assert!(message.starts_with("The Linux waifu2x runtime is not installed. Run:\n"));
        assert!(message.contains("Missing:\n"));
    }

    #[test]
    fn missing_anime4k_runtime_includes_install_guidance() {
        let application = Path::new("/does/not/exist/image2x");
        let data = run(application, request(selection(3)));
        assert_eq!(data["title"], json!("Linux runtime missing"));
        let message = data["message"].as_str().expect("failure message");
        assert!(message
            .ends_with("Use Install or update distributable components on the Compatibility tab."));
    }

    #[test]
    fn unknown_video_selector_is_unsupported() {
        let application = Path::new("/does/not/exist/image2x");
        let mut preflight = request(selection(0));
        preflight.image = Some(ImageFacts::default());
        preflight.video.enabled = true;
        preflight.video.selection = selection(12);
        let data = run(application, preflight);
        assert_eq!(data["title"], json!("Unsupported Linux workload"));
        assert_eq!(
            data["message"],
            json!("The selected video engine or model is unavailable on Linux.")
        );
    }

    #[test]
    fn image_facts_are_requested_when_absent() {
        let application = Path::new("/does/not/exist/image2x");
        let mut preflight = request(selection(0));
        preflight.image = None;
        let data = run(application, preflight);
        assert_eq!(data["allowed"], json!(true));
        assert_eq!(data["image_required"], json!(true));
    }

    #[test]
    fn complete_waifu2x_installation_passes_the_preflight() {
        let application = directory("complete");
        install_waifu2x(&application);
        let data = run(&application, request(selection(0)));
        assert_eq!(data["allowed"], json!(true));
        assert_eq!(data["image_required"], json!(false));
        std::fs::remove_dir_all(&application).expect("temporary directory removal");
    }

    #[test]
    fn still_selection_models_match_the_selector_widgets() {
        let mut selection = selection(0);
        assert_eq!(image_model(&selection, 0), "waifu2x-upconv-anime");
        selection.waifu2x_style = 1;
        assert_eq!(image_model(&selection, 0), "waifu2x-upconv-photo");
        selection.waifu2x_variant = 1;
        assert_eq!(image_model(&selection, 0), "waifu2x-cunet");
        assert_eq!(image_model(&selection, 5), "realsr-df2k-jpeg");
        selection.realsr_model = 1;
        assert_eq!(image_model(&selection, 5), "realsr-df2k");
        selection.realcugan_variant_text = "models-se".into();
        selection.realcugan_scale = 4;
        selection.realcugan_denoise = "denoise2x".into();
        assert_eq!(image_model(&selection, 8), "realcugan-se-up4x-denoise2x");
        selection.realesrgan_style = 0;
        selection.realesrgan_2d = 4;
        assert_eq!(image_model(&selection, 7), "RealESRGANv2-animevideo-xsx2");
        selection.realesrgan_style = 1;
        selection.realesrgan_3d = 2;
        assert_eq!(image_model(&selection, 7), "realesr-general-wdn-x4v3");
        assert_eq!(image_model(&selection, 5), "realsr-df2k");
    }

    #[test]
    fn video_selection_models_match_the_selector_widgets() {
        let mut selection = selection(0);
        assert_eq!(video_model(&selection, 1), "models_rgb");
        assert_eq!(video_model(&selection, 2), "anime4k");
        assert_eq!(video_model(&selection, 3), "srmd");
        assert_eq!(video_model(&selection, 4), "caffe");
        assert_eq!(video_model(&selection, 6), "srmd-cuda");
        selection.realesrgan_style = 0;
        selection.realesrgan_2d_text = "realesrgan-x4plus".into();
        assert_eq!(video_model(&selection, 7), "realesrgan-x4plus");
        selection.realcugan_variant = 1;
        selection.realcugan_variant_text = "models-pro".into();
        assert_eq!(video_model(&selection, 8), "models-pro");
        selection.realcugan_variant = 4;
        assert_eq!(video_model(&selection, 8), "");
    }

    #[test]
    fn animation_rows_split_by_the_capability_each_one_needs() {
        let facts = GifFacts {
            rows: vec![
                GifRow {
                    path: "/media/clip.GIF".into(),
                    run: true,
                },
                GifRow {
                    path: "/media/still.apng".into(),
                    run: true,
                },
            ],
            ..GifFacts::default()
        };
        let classified = facts.classify();
        assert!(classified.scheduled);
        assert!(classified.has_gif);
        assert!(classified.has_apng);
        assert!(!classified.unsupported);
    }

    #[test]
    fn animation_rows_skipped_by_the_video_validation_do_not_count() {
        let facts = GifFacts {
            enabled: true,
            rows: vec![
                GifRow {
                    path: "/media/skipped.gif".into(),
                    run: false,
                },
                GifRow {
                    path: "/media/clip.webp".into(),
                    run: true,
                },
            ],
            ..GifFacts::default()
        };
        let classified = facts.classify();
        assert!(classified.scheduled);
        assert!(!classified.has_gif);
        assert!(classified.unsupported);
        // Without the video validation every row is scheduled.
        let all = GifFacts {
            enabled: false,
            ..facts
        };
        assert!(all.classify().has_gif);
    }

    #[test]
    fn animation_rows_without_any_file_are_not_scheduled() {
        assert_eq!(
            GifFacts::default().classify(),
            super::GifClassification::default()
        );
    }
}
