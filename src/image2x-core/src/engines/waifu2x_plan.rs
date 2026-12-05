//! Still-image stage planning for waifu2x-ncnn-vulkan.

use serde::{Deserialize, Serialize};

/// File naming and scale inputs supplied by the Qt image worker.
#[derive(Debug, Deserialize)]
pub struct Waifu2xPlanRequest {
    pub input_path: String,
    pub directory: String,
    pub base_name: String,
    pub extension: String,
    pub scale: u32,
    pub denoise: i32,
}

/// One engine invocation, excluding the GUI-selected engine settings.
#[derive(Debug, Serialize)]
pub struct Waifu2xStage {
    pub input_path: String,
    pub output_path: String,
    pub args: Vec<String>,
}

/// The power-of-two scale and its sequential engine invocations.
#[derive(Debug, Serialize)]
pub struct Waifu2xPlan {
    pub scale: u32,
    pub stages: Vec<Waifu2xStage>,
}

/// Per-pass device selection, captured by the UI's existing GPU scheduler.
#[derive(Clone, Debug, Deserialize)]
pub struct Waifu2xDevice {
    pub gpu: Option<String>,
    pub tile: u32,
}

/// Engine settings for a still-image job.
#[derive(Debug, Deserialize)]
pub struct Waifu2xOptions {
    pub model: String,
    pub tta: bool,
    pub devices: Vec<Waifu2xDevice>,
}

/// Build the executable stages from typed settings and the discovered runtime.
pub fn executable_stages(
    plan: &Waifu2xPlan,
    options: &Waifu2xOptions,
    runtime: &std::path::Path,
) -> Result<Vec<crate::ipc::protocol::ImageJobStage>, String> {
    let model = match options.model.as_str() {
        "waifu2x-cunet" => "models-cunet",
        "waifu2x-upconv-anime" => "models-upconv_7_anime_style_art_rgb",
        "waifu2x-upconv-photo" => "models-upconv_7_photo",
        _ => return Err("unsupported waifu2x model".into()),
    };
    if options.devices.len() != plan.stages.len() {
        return Err("waifu2x device count does not match stages".into());
    }
    let model_path = runtime.join(model);
    let model_path = model_path
        .to_str()
        .ok_or("waifu2x model path is not UTF-8")?;
    plan.stages
        .iter()
        .zip(&options.devices)
        .map(|(stage, device)| {
            let mut args = stage.args.clone();
            args.extend(["-g".into(), "0".into()]);
            if options.tta {
                args.push("-x".into());
            }
            if let Some(gpu) = &device.gpu {
                if gpu.is_empty() || !gpu.bytes().all(|byte| byte.is_ascii_digit()) {
                    return Err("invalid waifu2x GPU ID".into());
                }
                args.extend(["-g".into(), gpu.clone()]);
            }
            args.extend([
                "-t".into(),
                device.tile.to_string(),
                "-m".into(),
                model_path.into(),
                "-j".into(),
                "1:1:1".into(),
            ]);
            Ok(crate::ipc::protocol::ImageJobStage {
                input_path: stage.input_path.clone(),
                output_path: stage.output_path.clone(),
                args,
            })
        })
        .collect()
}

/// Plan the passes without touching files or starting processes.
pub fn plan(request: &Waifu2xPlanRequest) -> Result<Waifu2xPlan, String> {
    if request.input_path.is_empty()
        || request.scale == 0
        || request.base_name.contains('/')
        || request.extension.contains('/')
    {
        return Err("invalid waifu2x image planning parameters".into());
    }
    let scale = request
        .scale
        .max(2)
        .checked_next_power_of_two()
        .filter(|scale| *scale <= i32::MAX as u32)
        .ok_or_else(|| "waifu2x image scale is too large".to_owned())?;
    let mut input = request.input_path.clone();
    let mut stages = Vec::new();
    let mut current = 2;
    loop {
        let output = format!(
            "{}/{}_waifu2x_{}x_{}n_{}.png",
            request.directory, request.base_name, current, request.denoise, request.extension
        );
        if output == request.input_path {
            return Err("waifu2x output would overwrite the input".into());
        }
        let denoise = if stages.is_empty() {
            request.denoise
        } else {
            -1
        };
        stages.push(Waifu2xStage {
            input_path: input.clone(),
            output_path: output.clone(),
            args: vec![
                "-i".into(),
                input,
                "-o".into(),
                output.clone(),
                "-s".into(),
                "2".into(),
                "-n".into(),
                denoise.to_string(),
            ],
        });
        input = output;
        if current == scale {
            break;
        }
        current *= 2;
    }
    Ok(Waifu2xPlan { scale, stages })
}
