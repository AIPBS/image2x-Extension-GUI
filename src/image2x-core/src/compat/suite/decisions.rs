//! Final checkbox decisions derived from a validated compatibility snapshot.
use serde_json::{json, Map, Value};

fn state(value: &Value) -> Value {
    match value.as_str() {
        Some("pass") => Value::Bool(true),
        Some("fail") => Value::Bool(false),
        _ => Value::Null,
    }
}

fn classic(results: &Value) -> Value {
    let anime = &results["classic"]["anime4k"];
    let converter = &results["classic"]["waifu2x-converter"];
    let converter_cpu = converter["cpu_state"].as_str().unwrap_or("");
    let converter_gpu = converter["gpu_state"].as_str().unwrap_or("");
    // A converter run on either device is a pass; only two failures are a fail.
    let converter = if converter_cpu == "pass" || converter_gpu == "pass" {
        Value::Bool(true)
    } else if converter_cpu == "fail" && converter_gpu == "fail" {
        Value::Bool(false)
    } else {
        Value::Null
    };
    json!({"anime_cpu": state(&anime["cpu_state"]), "anime_gpu": state(&anime["gpu_state"]),
           "converter": converter})
}

fn unsupported(results: &Value) -> Value {
    let mut decisions = Map::new();
    if let Some(options) = results["unsupported"].as_object() {
        for (key, option) in options {
            let tested = option["tested"].as_bool().unwrap_or(true);
            decisions.insert(
                key.clone(),
                json!({"checked": tested, "passed": option["passed"].as_bool().unwrap_or(false)}),
            );
        }
    }
    Value::Object(decisions)
}

/// Flatten a validated snapshot into the values the checkboxes display.
pub(crate) fn applied(results: &Value) -> Value {
    json!({"engines": results["engines"], "utilities": results["utilities"],
           "proprietary": results["proprietary"], "unsupported": unsupported(results),
           "classic": classic(results)})
}

#[cfg(test)]
mod tests {
    use super::*;

    fn snapshot(
        anime_cpu: &str,
        anime_gpu: &str,
        converter_cpu: &str,
        converter_gpu: &str,
    ) -> Value {
        json!({
            "engines": {"waifu": {"gpu_passed": false, "cpu_passed": true}},
            "utilities": {"apng": true},
            "proprietary": {},
            "unsupported": {
                "waifu_fp16": {"tested": true, "passed": false},
                "srmd_cuda": {"tested": false, "passed": false}
            },
            "classic": {
                "anime4k": {"cpu_state": anime_cpu, "gpu_state": anime_gpu},
                "waifu2x-converter": {"cpu_state": converter_cpu, "gpu_state": converter_gpu}
            }
        })
    }

    #[test]
    fn classic_states_keep_untested_values() {
        let applied = applied(&snapshot("not_tested", "pass", "fail", "not_tested"));
        assert_eq!(applied["classic"]["anime_cpu"], Value::Null);
        assert_eq!(applied["classic"]["anime_gpu"], Value::Bool(true));
        assert_eq!(applied["classic"]["converter"], Value::Null);
    }

    #[test]
    fn converter_passes_on_either_device_and_fails_when_both_fail() {
        let either = snapshot("fail", "fail", "pass", "fail");
        assert_eq!(applied(&either)["classic"]["converter"], Value::Bool(true));
        let both = snapshot("fail", "fail", "fail", "fail");
        assert_eq!(applied(&both)["classic"]["converter"], Value::Bool(false));
    }

    #[test]
    fn unsupported_untested_options_are_not_applied() {
        let applied = applied(&snapshot(
            "not_tested",
            "not_tested",
            "not_tested",
            "not_tested",
        ));
        assert_eq!(
            applied["unsupported"]["waifu_fp16"]["checked"],
            Value::Bool(true)
        );
        assert_eq!(
            applied["unsupported"]["srmd_cuda"]["checked"],
            Value::Bool(false)
        );
        assert_eq!(applied["engines"]["waifu"]["cpu_passed"], Value::Bool(true));
    }
}
