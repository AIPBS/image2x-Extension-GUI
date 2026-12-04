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
