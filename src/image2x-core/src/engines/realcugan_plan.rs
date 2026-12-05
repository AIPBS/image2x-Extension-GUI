//! Real-CUGAN still-image scale and pass planning.

use serde::{Deserialize, Serialize};

use crate::engines::waifu2x_plan::Waifu2xStage;

#[derive(Debug, Deserialize)]
pub struct RealcuganPlanRequest {
    pub input_path: String,
    pub directory: String,
    pub base_name: String,
    pub extension: String,
    pub scale: i32,
    pub denoise: i32,
    pub always_use_2x: bool,
    #[serde(default)]
    pub settings: Option<RealcuganSettings>,
}

#[derive(Debug, Deserialize)]
pub struct RealcuganSettings {
    pub variant: i32,
    pub multi_gpu: bool,
    #[serde(default)]
    pub tta: Option<bool>,
    pub devices: Vec<RealcuganDevice>,
}

#[derive(Debug, Deserialize)]
pub struct RealcuganDevice {
    pub gpu: String,
    pub tile: String,
}

#[derive(Debug, Serialize)]
pub struct RealcuganPlan {
    pub scale: i32,
    pub initial_scale: i32,
    pub stages: Vec<Waifu2xStage>,
    pub model: Option<String>,
}

fn next_power(base: i32, target: i32) -> Result<i32, String> {
    let mut value = base;
    while value < target {
        value = value
            .checked_mul(base)
            .ok_or("Real-CUGAN scale is too large")?;
    }
    Ok(value)
}

fn scales(request: &RealcuganPlanRequest) -> Result<(i32, i32), String> {
    let target = request.scale;
    if target <= 1 {
        return Ok((2, 2));
    }
    if request.always_use_2x {
        return Ok((next_power(2, target)?, 2));
    }
    if target <= 4 {
        return Ok((target, target));
    }
    if 387_420_489 % target == 0 {
        return Ok((target, 3));
    }
    let even = target
        .checked_add(target % 2)
        .ok_or("Real-CUGAN scale is too large")?;
    if even & (even - 1) == 0 {
        return Ok((even, if even.trailing_zeros() % 2 == 0 { 4 } else { 2 }));
    }
    let two = next_power(2, target)?;
    let three = next_power(3, target)?;
    let four = next_power(4, target)?;
    let minimum = two.min(three).min(four);
    Ok((
        minimum,
        if minimum == four {
            4
        } else if minimum == three {
            3
        } else {
            2
        },
    ))
}

pub fn plan(request: &RealcuganPlanRequest) -> Result<RealcuganPlan, String> {
    if request.input_path.is_empty()
        || request.base_name.contains('/')
        || request.extension.contains('/')
    {
        return Err("invalid Real-CUGAN image planning parameters".into());
    }
    let (scale, initial_scale) = scales(request)?;
    let model = if let Some(settings) = &request.settings {
        let variant = match settings.variant {
            0 => "se",
            1 => "pro",
            2 => "nose",
            _ => return Err("invalid Real-CUGAN model variant".into()),
        };
        let denoise = match request.denoise {
            0 => "no-denoise",
            1 => "denoise1x",
            2 => "denoise2x",
            3 => "denoise3x",
            _ => return Err("invalid Real-CUGAN denoise level".into()),
        };
        Some(format!("realcugan-{variant}-up{initial_scale}x-{denoise}"))
    } else {
        None
    };
    let mut input = request.input_path.clone();
    let mut stages = Vec::new();
    let mut current = initial_scale;
    while current <= scale {
        let output = format!(
            "{}/{}_waifu2x_{}x_{}n_{}.png",
            request.directory, request.base_name, current, request.denoise, request.extension
        );
        if output == request.input_path {
            return Err("Real-CUGAN output would overwrite the input".into());
        }
        let denoise = if stages.is_empty() {
            request.denoise
        } else {
            -1
        };
        let mut args = vec![
            "-i".into(),
            input.clone(),
            "-o".into(),
            output.clone(),
            "-s".into(),
            initial_scale.to_string(),
            "-n".into(),
            denoise.to_string(),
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
                .ok_or("missing Real-CUGAN GPU settings for a pass")?;
            if device.tile.is_empty() || device.gpu.is_empty() {
                return Err("invalid Real-CUGAN GPU settings".into());
            }
            if settings.tta.unwrap_or(settings.multi_gpu) {
                args.push("-x".into());
            }
            if settings.multi_gpu {
                args.extend([
                    "-j".into(),
                    "1:1:1".into(),
                    "-g".into(),
                    device.gpu.clone(),
                    "-t".into(),
                    device.tile.clone(),
                ]);
            } else {
                if device.gpu != "auto" {
                    args.extend(["-g".into(), device.gpu.clone()]);
                }
                args.extend([
                    "-t".into(),
                    device.tile.clone(),
                    "-j".into(),
                    "1:1:1".into(),
                ]);
            }
            let variant = match settings.variant {
                0 => "models-se",
                1 => "models-pro",
                2 => "models-nose",
                _ => return Err("invalid Real-CUGAN model variant".into()),
            };
            args.extend(["-m".into(), variant.into()]);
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
        current = current
            .checked_mul(initial_scale)
            .ok_or("Real-CUGAN scale is too large")?;
    }
    Ok(RealcuganPlan {
        scale,
        initial_scale,
        stages,
        model,
    })
}
