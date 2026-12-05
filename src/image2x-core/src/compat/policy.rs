//! User-facing compatibility decisions independent of the widgets.
use serde_json::{json, Value};

/// Decide proprietary-model availability from one consistent inventory snapshot.
pub(crate) fn proprietary(
    models: &[crate::runtime::manifest::ModelRecord],
    runtimes: &[crate::runtime::RuntimeRecord],
) -> Value {
    let runtime_available = runtimes
        .iter()
        .any(|runtime| runtime.engine == "realesrgan-ncnn-vulkan" && runtime.available);
    let models: Vec<_> = models
        .iter()
        .filter(|model| model.distribution == "proprietary")
        .collect();
    let count = models.iter().filter(|model| model.available).count();
    let status = if !runtime_available {
        "runtime_missing"
    } else if count == 0 {
        "models_missing"
    } else {
        "available"
    };
    json!({
        "status":status, "status_valid":known_status(status),
        "group_enabled":runtime_available,
        "available_count":count, "total_count":models.len(),
        "models":models.iter().map(|model| json!({
            "name":model.name, "enabled":runtime_available && model.available
        })).collect::<Vec<_>>()
    })
}

/// The statuses the presentation can render; an unknown status is not trusted.
fn known_status(status: &str) -> bool {
    matches!(status, "runtime_missing" | "models_missing" | "available")
}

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
            "Install an independently obtained Linux SRMD CUDA executable and its models; GPU compatibility has not been tested.",
        ),
        (
            "caffe_cpu",
            "waifu2x-caffe (CPU)",
            "Install the Linux Caffe executable and models; CPU compatibility has not been tested.",
        ),
        (
            "caffe_gpu",
            "waifu2x-caffe (GPU)",
            "Install the Linux Caffe executable, models and compatible CUDA libraries; GPU compatibility has not been tested.",
        ),
        (
            "caffe_cudnn",
            "waifu2x-caffe (cuDNN)",
            "Install the Linux Caffe executable, models and compatible CUDA and cuDNN libraries; GPU compatibility has not been tested.",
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
    .map(|(key, name, advice)| {
        let code = match key {
            "waifu_fp16" | "waifu_old" => "legacy_runtime",
            "srmd_cuda" => "cuda_runtime",
            "rtx" => "rtx_driver",
            "maxine" => "nvidia_sdk",
            _ => "no_runtime",
        };
        let tested = !matches!(key, "srmd_cuda" | "caffe_cpu" | "caffe_gpu" | "caffe_cudnn");
        json!({"key":key, "name":name, "advice":advice, "advice_code":code, "passed":false, "tested":tested})
    })
    .collect()
}

pub(crate) fn engine_advice(key: &str) -> &'static str {
    match key {
        "waifu" => "bundled_runtime",
        "srmd" => "no_runtime",
        "realsr" => "realsr_runtime",
        "rife" => "rife_runtime",
        "cain" => "cain_runtime",
        "dain" => "dain_runtime",
        "realesrgan" => "realesrgan_runtime",
        "realcugan" => "realcugan_runtime",
        "ifrnet" => "ifrnet_runtime",
        _ => "none",
    }
}

pub(crate) fn engine(result: &crate::compat::engine_probe::CompatibilityProbe) -> Value {
    let gpu = &result.gpu;
    // A rejected device is reported by code; the presentation words it.
    let software_device = !gpu.passed && !gpu.device_accepted && !gpu.device_name.is_empty();
    let cpu_state = match &result.cpu {
        None => "not tested",
        Some(cpu) if cpu.passed => "pass",
        Some(_) => "fail",
    };
    json!({"gpu_passed":gpu.passed, "compatible":gpu.passed || result.cpu.as_ref().is_some_and(|cpu| cpu.passed), "gpu_diagnostic":gpu.diagnostic,
           "gpu_diagnostic_code":if software_device { "software_device" } else { "" },
           "gpu_device_name":gpu.device_name,
           "cpu_passed":result.cpu.as_ref().is_some_and(|cpu| cpu.passed),
           "cpu_tested":result.cpu.is_some(),
           "cpu_diagnostic":result.cpu.as_ref().map(|cpu| cpu.diagnostic.as_str()).unwrap_or(""),
           "gpu_state":if gpu.passed { "pass" } else { "fail" }, "cpu_state":cpu_state})
}

/// Compute whether each displayed CPU checkbox is enabled.
pub(crate) fn pair_policy(events: &[Value]) -> Value {
    let keys = [
        "waifu",
        "waifu_fp16",
        "waifu_old",
        "srmd",
        "anime_gpu",
        "srmd_cuda",
        "converter",
        "caffe_gpu",
        "caffe_cudnn",
        "realsr",
        "realesrgan",
        "realcugan",
        "rife",
        "cain",
        "dain",
        "ifrnet",
        "rtx",
        "maxine",
    ];
    let mut enabled = serde_json::Map::new();
    for key in keys {
        let not_tested = events.iter().any(|event| {
            (event["kind"] == "unsupported"
                && event["options"].as_array().is_some_and(|options| {
                    options
                        .iter()
                        .any(|option| option["key"] == key && option["tested"] == false)
                }))
                || (event["kind"] == "classic"
                    && ((key == "anime_gpu" && event["key"] == "anime4k")
                        || (key == "converter" && event["key"] == "waifu2x-converter"))
                    && event["gpu_state"] == "not_tested")
        });
        let gpu_passed = events.iter().any(|event| match event["kind"].as_str() {
            Some("classic") => {
                ((key == "anime_gpu" && event["key"] == "anime4k")
                    || (key == "converter" && event["key"] == "waifu2x-converter"))
                    && event["gpu_state"] == "pass"
            }
            Some("engine") => event["key"] == key && event["result"]["gpu_passed"] == true,
            Some("unsupported") => event["options"].as_array().is_some_and(|options| {
                options
                    .iter()
                    .any(|option| option["key"] == key && option["passed"] == true)
            }),
            _ => false,
        });
        enabled.insert(
            key.into(),
            if not_tested {
                Value::Null
            } else {
                Value::Bool(!gpu_passed)
            },
        );
    }
    Value::Object(enabled)
}

#[cfg(test)]
mod tests {
    use super::known_status;

    #[test]
    fn only_rendered_policy_statuses_are_valid() {
        for status in ["runtime_missing", "models_missing", "available"] {
            assert!(known_status(status));
        }
        assert!(!known_status(""));
        assert!(!known_status("downloading"));
    }
}
