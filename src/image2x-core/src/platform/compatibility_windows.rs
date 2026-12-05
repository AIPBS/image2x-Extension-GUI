//! Windows bundled compatibility checks. Each child is supervised and reaped.
use serde_json::{json, Value};
use std::path::{Path, PathBuf};

struct Check {
    key: &'static str,
    program: &'static str,
    args: Vec<String>,
    output: Option<PathBuf>,
    retries: usize,
    reject_failed: bool,
    duration: bool,
}

pub(crate) fn run(
    application: &Path,
    directory: &Path,
    cancel: &crate::ipc::frame_cancel::Cancellation,
    mut emit: impl FnMut(Value) -> Result<(), String>,
) -> Result<(), String> {
    let fixture = application.join("Compatibility_Test");
    for name in [
        "Compatibility_Test.jpg",
        "Compatibility_Test_1.jpg",
        "CompatibilityTest_Video.mp4",
        "CompatibilityTest_GIF.gif",
        "CompatibilityTest_Sound.wav",
    ] {
        let path = fixture.join(name);
        if !std::fs::metadata(&path).is_ok_and(|meta| meta.is_file() && meta.len() > 0) {
            return Err(format!(
                "Required compatibility suite input is missing or empty: {}",
                path.display()
            ));
        }
    }
    let input = fixture
        .join("Compatibility_Test.jpg")
        .to_string_lossy()
        .into_owned();
    let second = fixture
        .join("Compatibility_Test_1.jpg")
        .to_string_lossy()
        .into_owned();
    let output = directory.join("res.png");
    let out = output.to_string_lossy().into_owned();
    let path = |p: &str| application.join(p).to_string_lossy().into_owned();
    let args = |parts: &[&str]| parts.iter().map(|s| (*s).to_owned()).collect::<Vec<_>>();
    let mut checks = Vec::new();
    let mut image = |key, program, options, reject_failed| {
        checks.push(Check {
            key,
            program,
            args: options,
            output: Some(output.clone()),
            retries: 3,
            reject_failed,
            duration: false,
        })
    };
    for (key, program, model) in [
        (
            "waifu",
            "waifu2x-ncnn-vulkan/waifu2x-ncnn-vulkan_waifu2xEX.exe",
            "waifu2x-ncnn-vulkan/models-upconv_7_anime_style_art_rgb",
        ),
        (
            "waifu_old",
            "waifu2x-ncnn-vulkan-old/waifu2x-ncnn-vulkan_waifu2xEX.exe",
            "waifu2x-ncnn-vulkan-old/models-upconv_7_anime_style_art_rgb",
        ),
        (
            "waifu_fp16",
            "waifu2x-ncnn-vulkan/waifu2x-ncnn-vulkan-fp16p_waifu2xEX.exe",
            "waifu2x-ncnn-vulkan/models-upconv_7_anime_style_art_rgb",
        ),
        (
            "srmd",
            "srmd-ncnn-vulkan/srmd-ncnn-vulkan_waifu2xEX.exe",
            "srmd-ncnn-vulkan/models-srmd",
        ),
    ] {
        image(
            key,
            program,
            args(&[
                "-i",
                &input,
                "-o",
                &out,
                "-s",
                "2",
                "-n",
                "0",
                "-t",
                "32",
                "-m",
                &path(model),
                "-j",
                "1:1:1",
            ]),
            true,
        );
    }
    image(
        "converter",
        "waifu2x-converter/waifu2x-converter-cpp_waifu2xEX.exe",
        args(&[
            "-i",
            &input,
            "-o",
            &out,
            "--scale-ratio",
            "2",
            "--noise-level",
            "1",
            "--block-size",
            "32",
            "--model-dir",
            &path("waifu2x-converter/models_rgb"),
        ]),
        false,
    );
    image(
        "anime_cpu",
        "Anime4K/Anime4K_waifu2xEX.exe",
        args(&["-i", &input, "-o", &out, "-z", "2"]),
        false,
    );
    image(
        "anime_gpu",
        "Anime4K/Anime4K_waifu2xEX.exe",
        args(&["-i", &input, "-o", &out, "-z", "2", "-q"]),
        false,
    );
    for (key, mode) in [
        ("caffe_cpu", "cpu"),
        ("caffe_gpu", "gpu"),
        ("caffe_cudnn", "cudnn"),
    ] {
        image(
            key,
            "waifu2x-caffe/waifu2x-caffe_waifu2xEX.exe",
            args(&[
                "-i",
                &input,
                "-o",
                &out,
                "-p",
                mode,
                "-m",
                "noise_scale",
                "-s",
                "2",
                "-n",
                "1",
                "-c",
                "32",
                "-b",
                "1",
                "--model_dir",
                &path("waifu2x-caffe/models/upconv_7_anime_style_art_rgb"),
            ]),
            false,
        );
    }
    image(
        "realsr",
        "realsr-ncnn-vulkan/realsr-ncnn-vulkan_waifu2xEX.exe",
        args(&[
            "-i",
            &input,
            "-o",
            &out,
            "-s",
            "4",
            "-t",
            "32",
            "-m",
            &path("realsr-ncnn-vulkan/models-DF2K_JPEG"),
        ]),
        true,
    );
    image(
        "srmd_cuda",
        "srmd-cuda/srmd-cuda_waifu2xEX.exe",
        args(&[
            "-i",
            &input,
            "-o",
            &out,
            "-s",
            "2",
            "-n",
            "0",
            "-m",
            &path("srmd-cuda/model"),
        ]),
        false,
    );
    for (key, program, model) in [
        (
            "rife",
            "rife-ncnn-vulkan/rife-ncnn-vulkan_waifu2xEX.exe",
            "rife-ncnn-vulkan/rife-v2.4",
        ),
        (
            "cain",
            "cain-ncnn-vulkan/cain-ncnn-vulkan_waifu2xEX.exe",
            "cain-ncnn-vulkan/cain",
        ),
        (
            "dain",
            "dain-ncnn-vulkan/dain-ncnn-vulkan_waifu2xEX.exe",
            "dain-ncnn-vulkan/best",
        ),
    ] {
        let mut arguments = args(&[
            "-0",
            &input,
            "-1",
            &second,
            "-o",
            &out,
            "-j",
            "1:1:1",
            "-m",
            &path(model),
        ]);
        if key == "dain" {
            arguments.extend(args(&["-t", "128"]));
        }
        image(key, program, arguments, true);
    }
    let video = fixture
        .join("CompatibilityTest_Video.mp4")
        .to_string_lossy()
        .into_owned();
    let audio = directory.join("audio.wav");
    let bmp = directory.join("converted.bmp");
    let gif = directory.join("result.gif");
    let profile = directory.join("profile.dp");
    for (key, program, arguments, result, duration) in [
        (
            "ffmpeg",
            "ffmpeg_waifu2xEX.exe",
            args(&["-y", "-i", &video, &audio.to_string_lossy()]),
            Some(audio),
            false,
        ),
        (
            "ffprobe",
            "ffprobe_waifu2xEX.exe",
            args(&[
                "-i",
                &video,
                "-v",
                "quiet",
                "-print_format",
                "ini",
                "-show_format",
            ]),
            None,
            true,
        ),
        (
            "imagemagick",
            "convert_waifu2xEX.exe",
            args(&[&input, &bmp.to_string_lossy()]),
            Some(bmp),
            false,
        ),
        (
            "gifsicle",
            "gifsicle_waifu2xEX.exe",
            args(&[
                "-O3",
                "-i",
                &path("Compatibility_Test/CompatibilityTest_GIF.gif"),
                "-o",
                &gif.to_string_lossy(),
            ]),
            Some(gif),
            false,
        ),
        (
            "sox",
            "SoX/sox_waifu2xEX.exe",
            args(&[
                &path("Compatibility_Test/CompatibilityTest_Sound.wav"),
                "-n",
                "noiseprof",
                &profile.to_string_lossy(),
            ]),
            Some(profile),
            false,
        ),
    ] {
        checks.push(Check {
            key,
            program,
            args: arguments,
            output: result,
            retries: 1,
            reject_failed: false,
            duration,
        });
    }
    emit(json!({"kind":"total", "total":checks.len()}))?;
    for check in checks {
        if cancel.is_cancelled() {
            return Err("Compatibility suite cancelled.".into());
        }
        emit(json!({"kind":"starting", "name":check.key}))?;
        let mut passed = false;
        let mut diagnostic = String::new();
        for _ in 0..check.retries {
            if cancel.is_cancelled() {
                return Err("Compatibility suite cancelled.".into());
            }
            if let Some(output) = &check.output {
                match std::fs::remove_file(output) {
                    Ok(()) => (),
                    Err(e) if e.kind() == std::io::ErrorKind::NotFound => (),
                    Err(e) => return Err(format!("cannot clear {}: {e}", output.display())),
                }
            }
            // The shared supervisor owns the child and its process tree until reaped.
            let result = crate::engines::frame_process::run(
                Path::new(&path(check.program)),
                &check.args,
                application,
                std::time::Instant::now() + std::time::Duration::from_secs(120),
                cancel,
            );
            if cancel.is_cancelled() {
                return Err("Compatibility suite cancelled.".into());
            }
            let failed = format!("{}\n{}", result.stdout, result.stderr)
                .to_lowercase()
                .contains("failed");
            passed = result.started
                && result.finished
                && !result.timed_out
                && result.exit_code == Some(0)
                && result.diagnostic.is_empty()
                && (!check.reject_failed || !failed)
                && if check.duration {
                    result.stdout.to_lowercase().contains("duration=")
                } else {
                    check.output.as_ref().is_some_and(|p| {
                        std::fs::metadata(p).is_ok_and(|m| m.is_file() && m.len() > 0)
                    })
                };
            diagnostic = result.diagnostic;
            if passed && (check.retries == 3 || matches!(check.key, "imagemagick" | "gifsicle")) {
                if let Some(output) = &check.output {
                    if let Err(error) =
                        crate::compat::compatibility_image::verify(application, output, cancel)
                    {
                        passed = false;
                        diagnostic = error;
                    }
                }
            }
            if !passed && diagnostic.is_empty() {
                diagnostic = format!(
                    "Probe did not produce a valid result (exit: {:?}).",
                    result.exit_code
                );
            }
            if passed {
                break;
            }
        }
        emit(json!({"kind":"windows", "key":check.key, "passed":passed, "diagnostic":diagnostic}))?;
    }
    emit(
        json!({"kind":"not_tested", "keys":["realesrgan", "realesrgan_cpu",
        "realcugan", "realcugan_cpu", "ifrnet", "ifrnet_cpu", "rtx", "maxine", "apng"]}),
    )?;
    Ok(())
}
