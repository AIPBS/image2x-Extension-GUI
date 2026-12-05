//! Waifu2x Converter command planning shared by image and frame jobs.
use crate::ipc::protocol::ImageJobStage;
use serde::{Deserialize, Serialize};
use std::path::Path;

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Settings {
    pub processor: Option<u32>,
    pub block_size: u32,
    pub disable_gpu: bool,
    pub force_opencl: bool,
    pub tta: bool,
}

pub(crate) fn validate_models(runtime: &Path, denoise: i32) -> Result<(), String> {
    if !(-1..=3).contains(&denoise) {
        return Err("invalid Waifu2x Converter denoise level".into());
    }
    // The upstream CLI loads the requested noise model even in scale-only mode.
    for name in [
        format!("noise{}_model.json", denoise.max(0)),
        "scale2.0x_model.json".into(),
    ] {
        let path = runtime.join("models_rgb").join(name);
        if !std::fs::metadata(&path).is_ok_and(|m| m.is_file() && m.len() > 0) {
            return Err(format!(
                "Waifu2x Converter model is unavailable: {}",
                path.display()
            ));
        }
    }
    Ok(())
}

pub(crate) fn plan(
    input: &str,
    output: &str,
    scale: u32,
    denoise: i32,
    runtime: &Path,
    settings: &Settings,
) -> Result<ImageJobStage, String> {
    if input.is_empty()
        || output.is_empty()
        || input == output
        || !(1..=1024).contains(&scale)
        || !(-1..=3).contains(&denoise)
    {
        return Err("invalid Waifu2x Converter image settings".into());
    }
    let model = runtime.join("models_rgb");
    let model = model
        .to_str()
        .ok_or("invalid Waifu2x Converter model path")?;
    let mut args = vec![
        "-i".into(),
        input.into(),
        "-o".into(),
        output.into(),
        "--scale-ratio".into(),
        scale.to_string(),
        "--mode".into(),
        if denoise == -1 {
            "scale"
        } else {
            "noise-scale"
        }
        .into(),
        "--noise-level".into(),
        denoise.max(0).to_string(),
        "--model-dir".into(),
        model.into(),
        "--block-size".into(),
        settings.block_size.to_string(),
        "-t".into(),
        if settings.tta { "1" } else { "0" }.into(),
    ];
    if let Some(processor) = settings.processor {
        args.extend(["-p".into(), processor.to_string()]);
    }
    if settings.disable_gpu {
        args.push("--disable-gpu".into());
    }
    if settings.force_opencl {
        args.push("--force-OpenCL".into());
    }
    Ok(ImageJobStage {
        input_path: input.into(),
        output_path: output.into(),
        args,
    })
}

#[cfg(test)]
mod tests {
    use super::{plan, Settings};
    use std::path::Path;

    #[test]
    fn preserves_converter_options_and_scale_only_mode() {
        let settings = Settings {
            processor: Some(2),
            block_size: 128,
            disable_gpu: false,
            force_opencl: true,
            tta: true,
        };
        let stage = plan(
            "input.png",
            "output.png",
            3,
            -1,
            Path::new("/runtime"),
            &settings,
        )
        .expect("valid Converter settings");
        assert!(stage.args.windows(2).any(|v| v == ["--mode", "scale"]));
        assert!(stage.args.windows(2).any(|v| v == ["--noise-level", "0"]));
        assert!(stage.args.windows(2).any(|v| v == ["-p", "2"]));
        assert!(stage.args.windows(2).any(|v| v == ["--block-size", "128"]));
        assert!(stage.args.windows(2).any(|v| v == ["-t", "1"]));
        assert!(stage.args.contains(&"--force-OpenCL".to_owned()));
        assert!(plan(
            "same.png",
            "same.png",
            2,
            0,
            Path::new("/runtime"),
            &settings
        )
        .is_err());
    }
}
