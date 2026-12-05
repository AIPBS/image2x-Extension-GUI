//! Still-image pass planning for Real-ESRGAN NCNN.

use crate::engines::still::waifu2x::plan::Waifu2xStage;
use serde::{Deserialize, Serialize};

#[derive(Clone, Debug, Deserialize)]
pub struct Gpu {
    pub id: String,
    pub tile: String,
    pub enabled: bool,
}

#[derive(Clone, Debug, Deserialize)]
pub struct RealEsrganPlanRequest {
    pub input_path: String,
    pub directory: String,
    pub base_name: String,
    pub extension: String,
    pub scale: i32,
    pub denoise: i32,
    pub anime: bool,
    pub model_index: usize,
    pub tta: bool,
    #[serde(default)]
    pub gpu_on_demand: bool,
    pub gpu: Option<String>,
    pub tile: i32,
    #[serde(default)]
    pub gpus: Vec<Gpu>,
    #[serde(default)]
    pub gpu_cursor: usize,
}

#[derive(Serialize)]
pub struct RealEsrganPlan {
    pub scale: u32,
    pub model: String,
    pub gpu_cursor: usize,
    pub stages: Vec<Waifu2xStage>,
}

#[derive(Debug, Deserialize)]
pub struct GpuSelection {
    pub gpus: Vec<Gpu>,
    pub cursor: i32,
}

#[derive(Serialize)]
pub struct SelectedGpu {
    pub gpu: String,
    pub tile: u32,
    pub next_cursor: usize,
}

pub(crate) fn select_gpu(request: GpuSelection) -> Result<SelectedGpu, String> {
    let count = request.gpus.len();
    if count == 0 {
        return Err("no enabled Real-ESRGAN GPU".into());
    }
    let mut cursor =
        usize::try_from(request.cursor.max(0)).map_err(|_| "invalid GPU cursor")? % count;
    for _ in 0..count {
        let selected = &request.gpus[cursor];
        cursor = (cursor + 1) % count;
        if selected.enabled {
            let tile = selected
                .tile
                .trim()
                .parse::<u32>()
                .map_err(|_| "invalid Real-ESRGAN GPU tile")?;
            if selected.id.is_empty() {
                return Err("invalid Real-ESRGAN GPU ID".into());
            }
            return Ok(SelectedGpu {
                gpu: selected.id.clone(),
                tile,
                next_cursor: cursor,
            });
        }
    }
    Err("no enabled Real-ESRGAN GPU".into())
}

fn next_power(base: i32, target: i32) -> Result<i32, String> {
    let mut value = base;
    while value < target {
        value = value
            .checked_mul(base)
            .ok_or("Real-ESRGAN scale is too large")?;
    }
    Ok(value)
}

fn scales(target: i32) -> Result<(i32, i32), String> {
    if target <= 1 {
        return Ok((2, 2));
    }
    if target <= 4 {
        return Ok((target, target));
    }
    if 387_420_489 % target == 0 {
        return Ok((target, 3));
    }
    let even = target
        .checked_add(target % 2)
        .ok_or("Real-ESRGAN scale is too large")?;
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

pub fn plan(request: &RealEsrganPlanRequest) -> Result<RealEsrganPlan, String> {
    if request.input_path.is_empty()
        || request.directory.is_empty()
        || request.base_name.contains('/')
        || request.base_name.contains('\\')
        || request.extension.contains('/')
        || request.extension.contains('\\')
    {
        return Err("invalid Real-ESRGAN image planning parameters".into());
    }
    let models: &[&str] = if request.anime {
        &[
            "realesr-animevideov3-x2",
            "realesr-animevideov3-x3",
            "realesr-animevideov3-x4",
            "realesrgan-x4plus-anime",
            "RealESRGANv2-animevideo-xsx2",
            "RealESRGANv2-animevideo-xsx4",
        ]
    } else {
        &[
            "realesrgan-x4plus",
            "realesr-general-x4v3",
            "realesr-general-wdn-x4v3",
        ]
    };
    let model = *models
        .get(request.model_index)
        .ok_or("invalid Real-ESRGAN model selection")?;
    let (scale, initial) = scales(request.scale)?;
    let mut current = initial;
    let mut input = request.input_path.clone();
    let mut stages = Vec::new();
    let mut cursor = if request.gpus.is_empty() {
        0
    } else {
        request.gpu_cursor % request.gpus.len()
    };
    loop {
        let output = format!(
            "{}/{}_waifu2x_{}x_{}n_{}.png",
            request.directory, request.base_name, current, request.denoise, request.extension
        );
        if output == request.input_path {
            return Err("image output would overwrite input".into());
        }
        let mut args = vec![
            "-i".into(),
            input.clone(),
            "-o".into(),
            output.clone(),
            "-s".into(),
            initial.to_string(),
        ];
        if request.tta {
            args.push("-x".into());
            args.extend(["-j".into(), "1:1:1".into()]);
            if !request.gpu_on_demand {
                let mut selected = None;
                for _ in 0..request.gpus.len() {
                    let gpu = &request.gpus[cursor];
                    cursor = (cursor + 1) % request.gpus.len();
                    if gpu.enabled {
                        selected = Some(gpu);
                        break;
                    }
                }
                if let Some(gpu) = selected {
                    if gpu.id.is_empty() || gpu.tile.is_empty() {
                        return Err("invalid Real-ESRGAN GPU selection".into());
                    }
                    args.extend(["-g".into(), gpu.id.clone(), "-t".into(), gpu.tile.clone()]);
                } else {
                    if let Some(gpu) = &request.gpu {
                        args.extend(["-g".into(), gpu.clone()]);
                    }
                    args.extend(["-t".into(), request.tile.to_string()]);
                }
            }
        } else {
            if let Some(gpu) = &request.gpu {
                args.extend(["-g".into(), gpu.clone()]);
            }
            args.extend([
                "-t".into(),
                request.tile.to_string(),
                "-j".into(),
                "1:1:1".into(),
            ]);
        }
        args.extend(["-m".into(), "models".into(), "-n".into(), model.into()]);
        stages.push(Waifu2xStage {
            input_path: input,
            output_path: output.clone(),
            args,
        });
        input = output;
        if current == scale {
            break;
        }
        current = current
            .checked_mul(initial)
            .ok_or("Real-ESRGAN scale is too large")?;
    }
    Ok(RealEsrganPlan {
        scale: scale as u32,
        model: model.into(),
        gpu_cursor: cursor,
        stages,
    })
}
