//! RealSR still-image scale and pass planning.

use crate::engines::waifu2x_plan::Waifu2xStage;
use serde::{Deserialize, Serialize};

#[derive(Debug, Deserialize)]
pub struct RealsrPlanRequest {
    pub input_path: String,
    pub directory: String,
    pub base_name: String,
    pub extension: String,
    pub scale: i32,
    #[serde(default)]
    pub settings: Option<RealsrSettings>,
}

#[derive(Debug, Deserialize)]
pub struct RealsrSettings {
    pub variant: i32,
    pub engine_directory: String,
    pub tta: bool,
    pub multi_gpu: bool,
    pub devices: Vec<RealsrDevice>,
}

#[derive(Debug, Deserialize)]
pub struct RealsrDevice {
    pub gpu: String,
    pub tile: String,
}

#[derive(Debug, Serialize)]
pub struct RealsrPlan {
    pub scale: i32,
    pub stages: Vec<Waifu2xStage>,
    pub model: Option<String>,
}

pub fn plan(request: &RealsrPlanRequest) -> Result<RealsrPlan, String> {
    if request.input_path.is_empty()
        || request.scale <= 0
        || request.base_name.contains('/')
        || request.extension.contains('/')
    {
        return Err("invalid RealSR image planning parameters".into());
    }
    let mut scale: i32 = 4;
    while scale < request.scale {
        scale = scale.checked_mul(4).ok_or("RealSR scale is too large")?;
    }
    let mut input = request.input_path.clone();
    let mut current = 4;
    let mut stages = Vec::new();
    let model = match &request.settings {
        Some(settings) => Some(
            match settings.variant {
                0 => "realsr-df2k-jpeg",
                1 => "realsr-df2k",
                _ => return Err("invalid RealSR model variant".into()),
            }
            .to_owned(),
        ),
        None => None,
    };
    loop {
        let output = format!(
            "{}/{}_waifu2x_{}x_{}.png",
            request.directory, request.base_name, current, request.extension
        );
        if output == request.input_path {
            return Err("RealSR output would overwrite the input".into());
        }
        let mut args = vec![
            "-i".into(),
            input.clone(),
            "-o".into(),
            output.clone(),
            "-s".into(),
            "4".into(),
        ];
        if let Some(settings) = &request.settings {
            let device = settings
                .devices
                .get(stages.len())
                .or_else(|| {
                    if settings.devices.len() == 1 {
                        settings.devices.first()
                    } else {
                        None
                    }
                })
                .ok_or("missing RealSR GPU settings for a pass")?;
            if device.gpu.is_empty()
                || device.tile.is_empty()
                || settings.engine_directory.is_empty()
            {
                return Err("invalid RealSR engine settings".into());
            }
            if !settings.multi_gpu {
                if device.gpu != "auto" {
                    args.extend(["-g".into(), device.gpu.clone()]);
                }
                args.extend(["-t".into(), device.tile.clone()]);
            }
            if settings.tta {
                args.push("-x".into());
            }
            let directory = match settings.variant {
                0 => "models-DF2K_JPEG",
                1 => "models-DF2K",
                _ => return Err("invalid RealSR model variant".into()),
            };
            args.extend([
                "-m".into(),
                format!("{}/{directory}", settings.engine_directory),
                "-j".into(),
                "1:1:1".into(),
            ]);
            if settings.multi_gpu {
                args.extend([
                    "-g".into(),
                    device.gpu.clone(),
                    "-t".into(),
                    device.tile.clone(),
                ]);
            }
        }
        stages.push(Waifu2xStage {
            input_path: input.clone(),
            output_path: output.clone(),
            args,
        });
        input = output;
        if current == scale {
            break;
        }
        current = current.checked_mul(4).ok_or("RealSR scale is too large")?;
    }
    Ok(RealsrPlan {
        scale,
        stages,
        model,
    })
}
