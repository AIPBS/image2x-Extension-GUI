//! Engine compatibility suite ordering and command construction.

use std::path::Path;

use serde::Serialize;

/// Prepare the two tiny input images used by still-image and frame probes.
pub fn prepare(directory: &Path) -> std::io::Result<()> {
    if directory.as_os_str().is_empty() {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidInput,
            "empty compatibility directory",
        ));
    }
    std::fs::create_dir_all(directory)?;
    for (name, color) in [
        ("Compatibility_Test.png", 255),
        ("Compatibility_Test_1.png", 0),
    ] {
        let file = std::fs::File::create(directory.join(name))?;
        let mut encoder = png::Encoder::new(file, 32, 32);
        encoder.set_color(png::ColorType::Rgb);
        encoder.set_depth(png::BitDepth::Eight);
        let mut writer = encoder.write_header().map_err(std::io::Error::other)?;
        writer
            .write_image_data(&vec![color; 32 * 32 * 3])
            .map_err(std::io::Error::other)?;
    }
    Ok(())
}

#[derive(Serialize)]
pub struct Probe {
    pub(crate) name: String,
    pub(crate) key: String,
    pub(crate) program: String,
    pub(crate) cwd: String,
    pub(crate) args: Vec<String>,
    pub(crate) output_path: String,
    pub(crate) timeout_ms: u64,
    pub(crate) proprietary: bool,
}

/// Build the engine probes in the order shown by the compatibility screen.
pub fn plan(application: &Path, directory: &Path) -> Vec<Probe> {
    let root = crate::runtime::runtime_root(application);
    let input = directory.join("Compatibility_Test.png");
    let second = directory.join("Compatibility_Test_1.png");
    let output = directory.join("res.png");
    let input = input.to_string_lossy().into_owned();
    let second = second.to_string_lossy().into_owned();
    let output = output.to_string_lossy().into_owned();
    let mut probes = Vec::new();
    let mut add = |name: &str,
                   key: &str,
                   engine: &str,
                   options: Vec<String>,
                   timeout_ms: u64,
                   cwd: Option<String>,
                   output_path: String,
                   proprietary: bool| {
        let engine_dir = root.join(engine);
        probes.push(Probe {
            name: name.to_owned(),
            key: key.to_owned(),
            program: engine_dir.join(engine).to_string_lossy().into_owned(),
            cwd: cwd.unwrap_or_else(|| engine_dir.to_string_lossy().into_owned()),
            args: options,
            output_path,
            timeout_ms,
            proprietary,
        });
    };
    let args = |parts: &[&str]| parts.iter().map(|part| (*part).to_owned()).collect();
    add(
        "waifu2x-ncnn-vulkan",
        "waifu",
        "waifu2x-ncnn-vulkan",
        args(&[
            "-i",
            &input,
            "-o",
            &output,
            "-s",
            "2",
            "-n",
            "0",
            "-t",
            "32",
            "-m",
            "models-upconv_7_anime_style_art_rgb",
            "-j",
            "1:1:1",
        ]),
        60000,
        None,
        output.clone(),
        false,
    );
    add(
        "RealSR-NCNN-Vulkan",
        "realsr",
        "realsr-ncnn-vulkan",
        args(&[
            "-i",
            &input,
            "-o",
            &output,
            "-s",
            "4",
            "-t",
            "32",
            "-m",
            "models-DF2K",
        ]),
        60000,
        None,
        output.clone(),
        false,
    );
    add(
        "SRMD-NCNN-Vulkan",
        "srmd",
        "srmd-ncnn-vulkan",
        args(&[
            "-i",
            &input,
            "-o",
            &output,
            "-s",
            "2",
            "-n",
            "0",
            "-t",
            "32",
            "-m",
            "models-srmd",
        ]),
        30000,
        None,
        output.clone(),
        false,
    );
    add(
        "Real-ESRGAN",
        "realesrgan",
        "realesrgan-ncnn-vulkan",
        args(&[
            "-i",
            &input,
            "-o",
            &output,
            "-s",
            "2",
            "-n",
            "realesr-animevideov3-x2",
            "-t",
            "32",
            "-m",
            "models",
        ]),
        30000,
        None,
        output.clone(),
        false,
    );
    for model in crate::runtime::manifest::model_records(application)
        .into_iter()
        .filter(|model| model.distribution == "proprietary" && model.available)
    {
        if let Some(model_root) = model.root {
            let model_output = directory
                .join(format!("proprietary-{}.png", model.name))
                .to_string_lossy()
                .into_owned();
            let scale = if model.name.contains("W4xEX") || model.name.ends_with("-x4") {
                "4"
            } else {
                "2"
            };
            add(
                model.name,
                model.name,
                "realesrgan-ncnn-vulkan",
                args(&[
                    "-i",
                    &input,
                    "-o",
                    &model_output,
                    "-s",
                    scale,
                    "-n",
                    model.model,
                    "-t",
                    "32",
                    "-m",
                    "models",
                ]),
                60000,
                Some(
                    model_root
                        .join("realesrgan-ncnn-vulkan")
                        .to_string_lossy()
                        .into_owned(),
                ),
                model_output,
                true,
            );
        }
    }
    add(
        "Real-CUGAN",
        "realcugan",
        "realcugan-ncnn-vulkan",
        args(&[
            "-i",
            &input,
            "-o",
            &output,
            "-s",
            "2",
            "-n",
            "0",
            "-t",
            "32",
            "-m",
            "models-se",
        ]),
        30000,
        None,
        output.clone(),
        false,
    );
    for (name, key, engine, model, timeout) in [
        (
            "RIFE-NCNN-Vulkan",
            "rife",
            "rife-ncnn-vulkan",
            "rife-v4.6",
            30000,
        ),
        (
            "CAIN-NCNN-Vulkan",
            "cain",
            "cain-ncnn-vulkan",
            "cain",
            60000,
        ),
        (
            "DAIN-NCNN-Vulkan",
            "dain",
            "dain-ncnn-vulkan",
            "best",
            30000,
        ),
        (
            "IFRNet-NCNN-Vulkan",
            "ifrnet",
            "ifrnet-ncnn-vulkan",
            "IFRNet_Vimeo90K",
            30000,
        ),
    ] {
        add(
            name,
            key,
            engine,
            args(&[
                "-0", &input, "-1", &second, "-o", &output, "-j", "1:1:1", "-m", model,
            ]),
            timeout,
            None,
            output.clone(),
            false,
        );
    }
    probes
}
