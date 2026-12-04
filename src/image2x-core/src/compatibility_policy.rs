//! User-facing compatibility decisions independent of the widgets.
use serde_json::{json, Value};

pub(crate) fn unsupported() -> Vec<Value> {
    [
        (
            "waifu_fp16",
            "waifu2x-ncnn-vulkan (FP16)",
            "No separate Linux runtime is bundled; use the Latest option.",
        ),
        (
            "waifu_old",
            "waifu2x-ncnn-vulkan (legacy)",
            "No separate Linux runtime is bundled; use the Latest option.",
        ),
        (
            "srmd_cuda",
            "SRMD-CUDA",
            "This requires an upstream CUDA runtime; it is not an apt package.",
        ),
        (
            "converter",
            "waifu2x-converter",
            "No Linux runtime is bundled for this option.",
        ),
        (
            "anime_cpu",
            "Anime4K (CPU)",
            "No Linux runtime is bundled for this option.",
        ),
        (
            "anime_gpu",
            "Anime4K (GPU)",
            "No Linux runtime is bundled for this option.",
        ),
        (
            "caffe_cpu",
            "waifu2x-caffe (CPU)",
            "No Linux runtime is bundled for this option.",
        ),
        (
            "caffe_gpu",
            "waifu2x-caffe (GPU)",
            "No Linux runtime is bundled for this option.",
        ),
        (
            "caffe_cudnn",
            "waifu2x-caffe (cuDNN)",
            "No Linux runtime is bundled for this option.",
        ),
        (
            "rtx",
            "RTX Super Resolution",
            "This requires NVIDIA driver support; it is not an app package.",
        ),
        (
            "maxine",
            "NVIDIA Maxine",
            "This requires the NVIDIA Video Effects SDK; it is not an apt package.",
        ),
    ]
    .into_iter()
    .map(|(key, name, advice)| json!({"key":key, "name":name, "advice":advice, "passed":false}))
    .collect()
}

pub(crate) fn engine(result: &crate::engine_probe::CompatibilityProbe) -> Value {
    let gpu = &result.gpu;
    let gpu_diagnostic = if !gpu.passed && !gpu.device_accepted && !gpu.device_name.is_empty() {
        format!("Vulkan selected the software renderer '{}'. Install the hardware Vulkan driver for this machine with the system package manager, then run the test again.", gpu.device_name)
    } else {
        gpu.diagnostic.clone()
    };
    let cpu_state = match &result.cpu {
        None => "not tested",
        Some(cpu) if cpu.passed => "pass",
        Some(_) => "fail",
    };
    json!({"gpu_passed":gpu.passed, "gpu_diagnostic":gpu_diagnostic,
           "cpu_passed":result.cpu.as_ref().is_some_and(|cpu| cpu.passed),
           "cpu_tested":result.cpu.is_some(),
           "cpu_diagnostic":result.cpu.as_ref().map(|cpu| cpu.diagnostic.as_str()).unwrap_or(""),
           "gpu_state":if gpu.passed { "pass" } else { "fail" }, "cpu_state":cpu_state})
}

/// Build the summary and result dialog from recorded probe outcomes.
pub(crate) fn lines(events: &[Value]) -> (Vec<String>, Vec<String>) {
    let mut summary = vec!["Compatibility test results summary:".to_owned()];
    let mut details = vec!["Compatibility Test Results".to_owned(), String::new()];
    for event in events {
        let kind = event["kind"].as_str().unwrap_or("");
        if kind == "engine" && !event["proprietary"].as_bool().unwrap_or(false) {
            let name = event["name"].as_str().unwrap_or("");
            let result = &event["result"];
            let gpu = result["gpu_passed"].as_bool().unwrap_or(false);
            let cpu = result["cpu_passed"].as_bool().unwrap_or(false);
            let tested = result["cpu_tested"].as_bool().unwrap_or(false);
            summary.push(format!("{name}: {}", if gpu { "Yes" } else { "No" }));
            summary.push(format!(
                "{name} (CPU): {}",
                if !tested {
                    "Not tested"
                } else if cpu {
                    "Yes"
                } else {
                    "No"
                }
            ));
            details.push(format!(
                "{name} (GPU): {}",
                if gpu { "Compatible" } else { "Not compatible" }
            ));
            details.push(format!(
                "{name} (CPU): {}",
                if !tested {
                    "Not tested"
                } else if cpu {
                    "Compatible"
                } else {
                    "Not compatible"
                }
            ));
            if !gpu && !cpu {
                details.push(format!("  Action: Install the {name} runtime and models."));
            }
        } else if kind == "utility" {
            let key = event["key"].as_str().unwrap_or("");
            let name = match key {
                "apng" => "APNG Tools",
                "ffmpeg" => "FFmpeg",
                "ffprobe" => "FFprobe",
                "imagemagick" => "ImageMagick",
                "gifsicle" => "Gifsicle",
                "sox" => "SoX",
                _ => key,
            };
            let passed = event["passed"].as_bool().unwrap_or(false);
            summary.push(format!("{name}: {}", if passed { "Yes" } else { "No" }));
            details.push(format!(
                "{name}: {}",
                if passed {
                    "Compatible"
                } else {
                    "Not compatible"
                }
            ));
            if !passed {
                details.push(format!(
                    "  Action: {}",
                    event["guidance"].as_str().unwrap_or("")
                ));
            }
        } else if kind == "unavailable" {
            let name = event["name"].as_str().unwrap_or("");
            summary.push(format!("{name}: No"));
            summary.push(format!("{name} (CPU): Not tested"));
            details.push(format!("{name} (GPU): Not compatible"));
            details.push(format!("{name} (CPU): Not tested"));
            details
                .push("  Action: Install the Linux runtime supplied with this application.".into());
        } else if kind == "unsupported" {
            if let Some(options) = event["options"].as_array() {
                for option in options {
                    let name = option["name"].as_str().unwrap_or("");
                    let advice = option["advice"].as_str().unwrap_or("");
                    summary.push(format!("{name}: No"));
                    details.push(format!("{name}: Not compatible"));
                    details.push(format!("  Action: {advice}"));
                }
            }
        }
    }
    (summary, details)
}

/// Select the same Windows options previously chosen after a completed suite.
pub(crate) fn windows_recommendation(events: &[Value]) -> Value {
    let passed = |key: &str| {
        events.iter().any(|event| {
            event["kind"] == "windows" && event["key"] == key && event["passed"] == true
        })
    };
    let frame = ["rife", "cain", "dain"].iter().position(|key| passed(key));
    let choices = [
        ("waifu", 0, 0, Some(0), None, None),
        ("caffe_gpu", 4, 4, None, Some(1), None),
        ("caffe_cudnn", 4, 4, None, Some(2), None),
        ("waifu_fp16", 0, 0, Some(1), None, None),
        ("waifu_old", 0, 0, Some(2), None, None),
        ("srmd", 2, 3, None, None, None),
        ("converter", 1, 1, None, None, None),
        ("anime_gpu", 3, 2, None, None, Some(true)),
        ("anime_cpu", 3, 2, None, None, Some(false)),
        ("caffe_cpu", 4, 4, None, Some(0), None),
        ("realsr", 5, 5, None, None, None),
        ("srmd_cuda", 6, 6, None, None, None),
    ];
    let selection = choices.into_iter().find(|choice| passed(choice.0)).map(
        |(_, image, video, version, caffe, anime)| {
            json!({
                "image":image, "video":video, "version":version, "caffe":caffe, "anime_gpu":anime
            })
        },
    );
    json!({"frame":frame, "selection":selection,
           "warn_tools":(["ffmpeg","ffprobe","imagemagick","gifsicle","sox"].iter().any(|key| !passed(key))),
           "warn_frames":!passed("rife") && !passed("cain")})
}
