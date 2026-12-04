//! Real-CUGAN still-image scale and pass planning.

use serde::{Deserialize, Serialize};

use crate::waifu2x_plan::Waifu2xStage;

#[derive(Debug, Deserialize)]
pub struct RealcuganPlanRequest {
    pub input_path: String,
    pub directory: String,
    pub base_name: String,
    pub extension: String,
    pub scale: i32,
    pub denoise: i32,
    pub always_use_2x: bool,
}

#[derive(Debug, Serialize)]
pub struct RealcuganPlan {
    pub scale: i32,
    pub initial_scale: i32,
    pub stages: Vec<Waifu2xStage>,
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
    let mut input = request.input_path.clone();
    let mut stages = Vec::new();
    let mut current = initial_scale;
    while current <= scale {
        let output = format!(
            "{}/{}_waifu2x_{}x_{}n_{}.png",
            request.directory, request.base_name, current, request.denoise, request.extension
        );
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
                initial_scale.to_string(),
                "-n".into(),
                denoise.to_string(),
            ],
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
    })
}
