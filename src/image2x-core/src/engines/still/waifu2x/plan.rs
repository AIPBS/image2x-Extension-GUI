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

#[cfg(test)]
mod tests {
    use super::{executable_stages, plan, Waifu2xDevice, Waifu2xOptions, Waifu2xPlanRequest};
    use std::path::Path;

    fn request(scale: u32) -> Waifu2xPlanRequest {
        Waifu2xPlanRequest {
            input_path: "/work/input.png".into(),
            directory: "/work".into(),
            base_name: "input".into(),
            extension: "png".into(),
            scale,
            denoise: 2,
        }
    }

    fn options(model: &str, devices: Vec<Waifu2xDevice>) -> Waifu2xOptions {
        Waifu2xOptions {
            model: model.into(),
            tta: true,
            devices,
        }
    }

    #[test]
    fn plans_each_power_of_two_pass_with_one_denoise() {
        let plan = plan(&request(3)).expect("valid waifu2x plan");
        assert_eq!(plan.scale, 4);
        assert_eq!(plan.stages.len(), 2);
        assert!(plan.stages[0]
            .args
            .windows(2)
            .any(|pair| pair == ["-n", "2"]));
        assert!(plan.stages[1]
            .args
            .windows(2)
            .any(|pair| pair == ["-n", "-1"]));
        assert_eq!(plan.stages[1].input_path, plan.stages[0].output_path);
        assert!(plan.stages[0].output_path.contains("_waifu2x_2x_2n_"));
    }

    #[test]
    fn derives_model_arguments_and_per_pass_devices() {
        let plan = plan(&request(4)).expect("valid waifu2x plan");
        let stages = executable_stages(
            &plan,
            &options(
                "waifu2x-cunet",
                vec![
                    Waifu2xDevice {
                        gpu: Some("1".into()),
                        tile: 200,
                    },
                    Waifu2xDevice {
                        gpu: None,
                        tile: 100,
                    },
                ],
            ),
            Path::new("/runtime"),
        )
        .expect("valid waifu2x options");
        assert_eq!(stages.len(), 2);
        for (index, stage) in stages.iter().enumerate() {
            assert!(stage
                .args
                .windows(2)
                .any(|pair| pair == ["-m", "/runtime/models-cunet"]));
            assert!(stage.args.windows(2).any(|pair| pair == ["-j", "1:1:1"]));
            assert!(stage.args.contains(&"-x".to_owned()));
            let tile = if index == 0 { "200" } else { "100" };
            assert!(stage.args.windows(2).any(|pair| pair == ["-t", tile]));
        }
        assert!(stages[0].args.windows(2).any(|pair| pair == ["-g", "1"]));
    }

    #[test]
    fn maps_every_model_directory() {
        let plan = plan(&request(2)).expect("valid waifu2x plan");
        for (model, directory) in [
            ("waifu2x-cunet", "models-cunet"),
            (
                "waifu2x-upconv-anime",
                "models-upconv_7_anime_style_art_rgb",
            ),
            ("waifu2x-upconv-photo", "models-upconv_7_photo"),
        ] {
            let stages = executable_stages(
                &plan,
                &options(
                    model,
                    vec![Waifu2xDevice {
                        gpu: None,
                        tile: 100,
                    }],
                ),
                Path::new("/runtime"),
            )
            .expect("valid waifu2x model");
            assert!(stages[0]
                .args
                .windows(2)
                .any(|pair| pair == ["-m", &format!("/runtime/{directory}")]));
        }
        assert!(executable_stages(
            &plan,
            &options(
                "waifu2x-missing",
                vec![Waifu2xDevice {
                    gpu: None,
                    tile: 100,
                }],
            ),
            Path::new("/runtime"),
        )
        .is_err());
    }

    #[test]
    fn rejects_a_device_count_that_does_not_match_the_passes() {
        let plan = plan(&request(4)).expect("valid waifu2x plan");
        assert!(executable_stages(
            &plan,
            &options(
                "waifu2x-cunet",
                vec![Waifu2xDevice {
                    gpu: None,
                    tile: 100,
                }],
            ),
            Path::new("/runtime"),
        )
        .is_err());
    }
}
