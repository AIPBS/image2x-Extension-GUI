//! Final checkbox decisions derived from a validated compatibility snapshot.
use serde_json::{json, Map, Value};

fn state(value: &Value) -> Option<bool> {
    match value.as_str() {
        Some("pass") => Some(true),
        Some("fail") => Some(false),
        _ => None,
    }
}

/// A tested state replaces the checkbox; an untested one leaves it untouched.
fn decision(passed: Option<bool>) -> Value {
    json!({"checked": passed.is_some(), "passed": passed.unwrap_or(false)})
}

fn classic(results: &Value) -> Value {
    let anime = &results["classic"]["anime4k"];
    let converter = &results["classic"]["waifu2x-converter"];
    // A converter run on either device is a pass; only two failures are a fail.
    let converter = match (
        state(&converter["cpu_state"]),
        state(&converter["gpu_state"]),
    ) {
        (Some(true), _) | (_, Some(true)) => Some(true),
        (Some(false), Some(false)) => Some(false),
        _ => None,
    };
    json!({"anime_cpu": decision(state(&anime["cpu_state"])),
           "anime_gpu": decision(state(&anime["gpu_state"])),
           "converter": decision(converter)})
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
        assert_eq!(
            applied["classic"]["anime_cpu"],
            json!({"checked": false, "passed": false})
        );
        assert_eq!(
            applied["classic"]["anime_gpu"],
            json!({"checked": true, "passed": true})
        );
        assert_eq!(
            applied["classic"]["converter"],
            json!({"checked": false, "passed": false})
        );
    }

    #[test]
    fn converter_passes_on_either_device_and_fails_when_both_fail() {
        let either = snapshot("fail", "fail", "pass", "fail");
        assert_eq!(
            applied(&either)["classic"]["converter"],
            json!({"checked": true, "passed": true})
        );
        let both = snapshot("fail", "fail", "fail", "fail");
        assert_eq!(
            applied(&both)["classic"]["converter"],
            json!({"checked": true, "passed": false})
        );
        // One device failing and the other untested is still an untested result.
        let half = snapshot("fail", "fail", "fail", "not_tested");
        assert_eq!(
            applied(&half)["classic"]["converter"],
            json!({"checked": false, "passed": false})
        );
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
