//! Real-CUGAN still-image scale and pass planning.

use serde::{Deserialize, Serialize};

use crate::engines::still::waifu2x::plan::Waifu2xStage;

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

/// One enabled device from the multi-GPU settings list.
#[derive(Debug, Deserialize)]
pub struct MediaDevice {
    pub id: String,
    pub tile: String,
    #[serde(default = "enabled")]
    pub enabled: bool,
}

fn enabled() -> bool {
    true
}

/// Raw widget values for the Real-CUGAN frame engines.
#[derive(Debug, Deserialize)]
pub struct MediaOptions {
    pub multi_gpu: bool,
    pub gpu: String,
    pub tile: String,
    pub threads: u32,
    pub tta: bool,
    pub variant: i32,
    #[serde(default)]
    pub devices: Vec<MediaDevice>,
}

#[derive(Debug, Serialize)]
pub struct MediaPlan {
    pub options: Vec<String>,
    pub model: String,
}

/// Frame-engine argv for Real-CUGAN GIF, APNG and video passes.
///
/// A multi-GPU split keeps one thread per enabled device; the exchange then
/// replaces the device lists with the allocated GPU for each pass.
pub fn media_options(request: &MediaOptions) -> Result<MediaPlan, String> {
    let model = match request.variant {
        0 => "models-se",
        1 => "models-pro",
        2 => "models-nose",
        _ => return Err("invalid Real-CUGAN model variant".into()),
    };
    let mut options = Vec::new();
    if request.multi_gpu {
        let devices: Vec<&MediaDevice> = request.devices.iter().filter(|d| d.enabled).collect();
        if devices.is_empty() {
            return Err("no enabled Real-CUGAN GPU".into());
        }
        let ids: Vec<&str> = devices.iter().map(|d| d.id.as_str()).collect();
        let tiles: Vec<&str> = devices.iter().map(|d| d.tile.as_str()).collect();
        let per_gpu = (request.threads as usize / devices.len()).max(1);
        let total = devices.len() * per_gpu;
        let jobs = vec![per_gpu.to_string(); devices.len()].join(",");
        options.extend([
            "-g".into(),
            ids.join(","),
            "-t".into(),
            tiles.join(","),
            "-j".into(),
            format!("{total}:{jobs}:{total}"),
        ]);
    } else {
        if request.gpu != "auto" {
            options.extend(["-g".into(), request.gpu.clone()]);
        }
        if request.tile.is_empty() {
            return Err("invalid Real-CUGAN tile size".into());
        }
        let threads = request.threads.to_string();
        options.extend([
            "-t".into(),
            request.tile.clone(),
            "-j".into(),
            format!("{threads}:{threads}:{threads}"),
        ]);
    }
    if request.tta {
        options.push("-x".into());
    }
    Ok(MediaPlan {
        options,
        model: model.into(),
    })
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

#[cfg(test)]
mod tests {
    use super::{
        media_options, plan, MediaDevice, MediaOptions, RealcuganDevice, RealcuganPlanRequest,
        RealcuganSettings,
    };

    fn media(multi_gpu: bool, threads: u32) -> MediaOptions {
        MediaOptions {
            multi_gpu,
            gpu: "1".into(),
            tile: "100".into(),
            threads,
            tta: multi_gpu,
            variant: 0,
            devices: vec![
                MediaDevice {
                    id: "0".into(),
                    tile: "96".into(),
                    enabled: true,
                },
                MediaDevice {
                    id: "1".into(),
                    tile: "64".into(),
                    enabled: true,
                },
                MediaDevice {
                    id: "2".into(),
                    tile: "32".into(),
                    enabled: false,
                },
            ],
        }
    }

    #[test]
    fn single_gpu_media_options_keep_the_requested_device() {
        let plan = media_options(&media(false, 4)).expect("valid options");
        assert_eq!(plan.options, ["-g", "1", "-t", "100", "-j", "4:4:4"]);
        assert_eq!(plan.model, "models-se");
    }

    #[test]
    fn multi_gpu_media_options_split_threads_per_device() {
        let plan = media_options(&media(true, 8)).expect("valid options");
        assert_eq!(
            plan.options,
            ["-g", "0,1", "-t", "96,64", "-j", "8:4,4:8", "-x"]
        );
        let mut request = media(true, 1);
        request.devices.retain(|device| device.id == "9");
        assert!(media_options(&request).is_err());
    }

    fn request(scale: i32, variant: i32, denoise: i32, multi_gpu: bool) -> RealcuganPlanRequest {
        let devices = if multi_gpu {
            vec![
                RealcuganDevice {
                    gpu: "0".into(),
                    tile: "100".into(),
                },
                RealcuganDevice {
                    gpu: "1".into(),
                    tile: "64".into(),
                },
            ]
        } else {
            vec![RealcuganDevice {
                gpu: "0".into(),
                tile: "100".into(),
            }]
        };
        RealcuganPlanRequest {
            input_path: "/work/input.png".into(),
            directory: "/work".into(),
            base_name: "input".into(),
            extension: "png".into(),
            scale,
            denoise,
            always_use_2x: false,
            settings: Some(RealcuganSettings {
                variant,
                multi_gpu,
                tta: Some(true),
                devices,
            }),
        }
    }

    #[test]
    fn derives_the_model_id_from_variant_and_denoise() {
        for (variant, denoise, model) in [
            (0, 0, "realcugan-se-up2x-no-denoise"),
            (1, 1, "realcugan-pro-up2x-denoise1x"),
            (2, 3, "realcugan-nose-up2x-denoise3x"),
        ] {
            let plan = plan(&request(2, variant, denoise, false)).expect("valid Real-CUGAN plan");
            assert_eq!(plan.model.as_deref(), Some(model));
        }
        assert!(plan(&request(2, 3, 0, false)).is_err());
        assert!(plan(&request(2, 0, 4, false)).is_err());
    }

    #[test]
    fn splits_each_pass_to_its_own_gpu() {
        let plan = plan(&request(16, 1, 1, true)).expect("valid Real-CUGAN plan");
        assert_eq!(plan.scale, 16);
        assert_eq!(plan.stages.len(), 2);
        for (index, (gpu, tile)) in [("0", "100"), ("1", "64")].into_iter().enumerate() {
            let args = &plan.stages[index].args;
            assert!(args.windows(2).any(|pair| pair == ["-g", gpu]));
            assert!(args.windows(2).any(|pair| pair == ["-t", tile]));
            assert!(args.windows(2).any(|pair| pair == ["-j", "1:1:1"]));
            assert!(args.windows(2).any(|pair| pair == ["-m", "models-pro"]));
            assert!(args.contains(&"-x".to_owned()));
        }
    }

    #[test]
    fn keeps_a_single_gpu_settings_block_for_every_pass() {
        let plan = plan(&request(16, 0, 2, false)).expect("valid Real-CUGAN plan");
        assert_eq!(plan.stages.len(), 2);
        for stage in &plan.stages {
            assert!(stage.args.windows(2).any(|pair| pair == ["-g", "0"]));
            assert!(stage.args.windows(2).any(|pair| pair == ["-t", "100"]));
        }
    }

    #[test]
    fn rejects_incomplete_gpu_settings() {
        let mut request = request(2, 0, 0, false);
        if let Some(settings) = &mut request.settings {
            settings.devices.clear();
        }
        assert!(plan(&request).is_err());
    }
}
