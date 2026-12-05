//! Animation engine, model, and scale preparation.

use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};

use super::{frame_names, text, EngineRequest};
use crate::runtime::{is_executable, runtime_root};

pub(super) struct Setup<'a> {
    pub engine: &'static str,
    pub root: PathBuf,
    pub input: PathBuf,
    pub names: Vec<OsString>,
    pub runtime: PathBuf,
    pub executable: PathBuf,
    pub model_path: PathBuf,
    pub extra_model: Option<&'a str>,
    pub actual: u32,
    pub base: u32,
}

pub(super) fn prepare<'a>(
    application: &Path,
    request: &'a EngineRequest,
    video: bool,
) -> Result<Setup<'a>, String> {
    let engine: &'static str = match request.engine.as_str() {
        "waifu2x-ncnn-vulkan" => "waifu2x-ncnn-vulkan",
        "srmd-ncnn-vulkan" => "srmd-ncnn-vulkan",
        "srmd-cuda" => "srmd-cuda",
        "waifu2x-caffe" => "waifu2x-caffe",
        "realsr-ncnn-vulkan" => "realsr-ncnn-vulkan",
        "realesrgan-ncnn-vulkan" => "realesrgan-ncnn-vulkan",
        "realcugan-ncnn-vulkan" => "realcugan-ncnn-vulkan",
        "waifu2x-converter" => "waifu2x-converter",
        "anime4k" => "anime4k",
        _ => return Err("unsupported animation engine".into()),
    };
    if request.scale == 0
        || request.scale > 1024
        || (!video && request.retry_count > 100)
        || request.force_retry_count > 100
        || request.threads.as_ref().is_some_and(|threads| {
            threads.is_empty()
                || !threads
                    .bytes()
                    .all(|b| b.is_ascii_digit() || b == b':' || b == b',')
        })
    {
        return Err("invalid animation engine settings".into());
    }
    let root =
        fs::canonicalize(&request.workspace).map_err(|e| format!("animation workspace: {e}"))?;
    let input = fs::canonicalize(&request.input).map_err(|e| format!("animation input: {e}"))?;
    if !input.starts_with(&root) || input == root {
        return Err("animation input must be inside its workspace".into());
    }
    let names = frame_names(&input, request.expected_frames)?;
    let runtime = fs::canonicalize(runtime_root(application).join(engine))
        .map_err(|e| format!("animation runtime: {e}"))?;
    let executable = runtime.join(
        crate::runtime::definition(engine)
            .ok_or("unknown animation runtime")?
            .executable,
    );
    if !executable.is_file() || !is_executable(&executable) {
        return Err("animation engine executable is unavailable".into());
    }
    if engine == "waifu2x-converter" {
        crate::engines::still::converter::validate_models(&runtime, request.denoise)?;
    }
    let (model, extra_model) = match engine {
        "waifu2x-ncnn-vulkan" => (
            match request.model.as_str() {
                "waifu2x-cunet" => "models-cunet",
                "waifu2x-upconv-anime" => "models-upconv_7_anime_style_art_rgb",
                "waifu2x-upconv-photo" => "models-upconv_7_photo",
                _ => return Err("invalid waifu2x animation model".into()),
            },
            None,
        ),
        "srmd-ncnn-vulkan" if request.model == "srmd" => ("models-srmd", None),
        "srmd-cuda" if request.model == "srmd-cuda" => ("model", None),
        "waifu2x-caffe"
            if matches!(
                request.model.as_str(),
                "anime_style_art"
                    | "anime_style_art_rgb"
                    | "cunet"
                    | "photo"
                    | "upconv_7_anime_style_art_rgb"
                    | "upconv_7_photo"
                    | "upresnet10"
            ) =>
        {
            ("models", Some(request.model.as_str()))
        }
        "waifu2x-converter" if request.model == "models_rgb" && request.converter.is_some() => {
            ("models_rgb", None)
        }
        "anime4k" if request.anime.is_some() => (".", None),
        "realsr-ncnn-vulkan" => (
            match request.model.as_str() {
                "realsr-df2k" => "models-DF2K",
                "realsr-df2k-jpeg" => "models-DF2K_JPEG",
                _ => return Err("invalid Real-SR animation model".into()),
            },
            None,
        ),
        "realcugan-ncnn-vulkan"
            if matches!(
                request.model.as_str(),
                "models-se" | "models-pro" | "models-nose"
            ) =>
        {
            (request.model.as_str(), None)
        }
        "realesrgan-ncnn-vulkan"
            if matches!(
                request.model.as_str(),
                "realesr-animevideov3-x2"
                    | "realesr-animevideov3-x3"
                    | "realesr-animevideov3-x4"
                    | "realesrgan-x4plus-anime"
                    | "RealESRGANv2-animevideo-xsx2"
                    | "RealESRGANv2-animevideo-xsx4"
                    | "realesrgan-x4plus"
                    | "realesr-general-x4v3"
                    | "realesr-general-wdn-x4v3"
            ) =>
        {
            ("models", Some(request.model.as_str()))
        }
        "realesrgan-ncnn-vulkan"
            if crate::runtime::manifest::PROPRIETARY_MODELS.contains(&request.model.as_str()) =>
        {
            ("models", Some(request.model.as_str()))
        }
        _ => return Err("invalid animation model".into()),
    };
    let model_directory = if engine == "waifu2x-caffe" {
        runtime.join(model).join(&request.model)
    } else if engine == "realesrgan-ncnn-vulkan"
        && crate::runtime::manifest::PROPRIETARY_MODELS.contains(&request.model.as_str())
    {
        crate::runtime::manifest::proprietary_model_roots(application)
            .into_iter()
            .map(|root| root.join("realesrgan-ncnn-vulkan").join("models"))
            .find(|path| crate::runtime::model_available(path, &request.model, true))
            .ok_or("Real-ESRGAN animation model is unavailable")?
    } else {
        runtime.join(model)
    };
    let model_path =
        fs::canonicalize(model_directory).map_err(|e| format!("animation model: {e}"))?;
    if !model_path.is_dir()
        || (engine != "realesrgan-ncnn-vulkan"
            || !crate::runtime::manifest::PROPRIETARY_MODELS.contains(&request.model.as_str()))
            && !model_path.starts_with(&runtime)
    {
        return Err("animation model is outside its runtime".into());
    }
    if let Some(name) = extra_model.filter(|_| engine != "waifu2x-caffe") {
        if !crate::runtime::model_available(&model_path, name, true) {
            return Err("Real-ESRGAN animation model is unavailable".into());
        }
    }
    let scale = i32::try_from(request.scale).map_err(|_| "invalid animation scale")?;
    let (actual, base) = if matches!(engine, "waifu2x-converter" | "anime4k") {
        (request.scale, request.scale)
    } else if engine == "waifu2x-ncnn-vulkan" {
        let plan = crate::engines::still::waifu2x::plan::plan(
            &crate::engines::still::waifu2x::plan::Waifu2xPlanRequest {
                input_path: "input".into(),
                directory: "work".into(),
                base_name: "frame".into(),
                extension: "png".into(),
                scale: request.scale,
                denoise: request.denoise,
            },
        )?;
        (plan.scale, 2)
    } else if engine == "realsr-ncnn-vulkan" {
        let plan = crate::engines::still::real::realsr::plan(
            &crate::engines::still::real::realsr::RealsrPlanRequest {
                input_path: "input".into(),
                directory: "work".into(),
                base_name: "frame".into(),
                extension: "png".into(),
                scale,
                settings: None,
            },
        )?;
        (plan.scale as u32, 4)
    } else if matches!(engine, "srmd-ncnn-vulkan" | "srmd-cuda" | "waifu2x-caffe") {
        if engine == "srmd-cuda" && (!(-1..=10).contains(&request.denoise) || request.tta) {
            return Err("invalid SRMD CUDA settings".into());
        }
        let plan = crate::engines::still::srmd::plan::plan(
            &crate::engines::still::srmd::plan::SrmdPlanRequest {
                input_path: "input".into(),
                directory: "work".into(),
                base_name: "frame".into(),
                extension: "png".into(),
                scale,
                denoise: request.denoise,
                model_path: text(&model_path)?,
                tta: request.tta,
                devices: vec![crate::engines::still::srmd::plan::SrmdDevice { gpu: None, tile: 0 }],
            },
        )?;
        (plan.scale as u32, plan.initial_scale as u32)
    } else if engine == "realesrgan-ncnn-vulkan" {
        let plan = crate::engines::still::realesrgan::plan::plan(
            &crate::engines::still::realesrgan::plan::RealEsrganPlanRequest {
                input_path: "input".into(),
                directory: "work".into(),
                base_name: "frame".into(),
                extension: "png".into(),
                scale,
                denoise: request.denoise,
                anime: false,
                model_index: 0,
                tta: request.tta,
                gpu_on_demand: true,
                gpu: None,
                tile: 0,
                gpus: Vec::new(),
                gpu_cursor: 0,
            },
        )?;
        let stage = plan
            .stages
            .first()
            .ok_or("Real-ESRGAN plan has no passes")?;
        let base = stage
            .args
            .windows(2)
            .find(|pair| pair[0] == "-s")
            .ok_or("Real-ESRGAN plan has no scale")?[1]
            .parse::<u32>()
            .map_err(|_| "invalid Real-ESRGAN pass scale")?;
        (plan.scale, base)
    } else {
        let plan = crate::engines::still::real::realcugan::plan(
            &crate::engines::still::real::realcugan::RealcuganPlanRequest {
                input_path: "input".into(),
                directory: "work".into(),
                base_name: "frame".into(),
                extension: "png".into(),
                scale,
                denoise: request.denoise,
                always_use_2x: request.always_use_2x && engine == "realcugan-ncnn-vulkan",
                settings: None,
            },
        )?;
        (plan.scale as u32, plan.initial_scale as u32)
    };
    Ok(Setup {
        engine,
        root,
        input,
        names,
        runtime,
        executable,
        model_path,
        extra_model,
        actual,
        base,
    })
}
