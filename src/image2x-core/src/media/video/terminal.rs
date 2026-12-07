//! Classify completed video jobs before sending their terminal response.

use serde_json::{json, Value};

pub(crate) fn classify(value: &mut Value) {
    let finished = matches!(
        value.get("status").and_then(Value::as_str),
        Some("Finished" | "Finished, original file deleted")
    );
    let output_reported = value.get("output_path").and_then(Value::as_str)
        .is_some_and(|path| !path.is_empty());
    if !finished || !output_reported {
        if let Some(object) = value.as_object_mut() {
            object.insert("status".into(), json!("Failed"));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::classify;
    use serde_json::json;

    #[test]
    fn missing_output_is_not_a_completed_job() {
        let mut result = json!({"status": "Finished", "output_path": "", "warning": "warning"});
        classify(&mut result);
        assert_eq!(result["status"], "Failed");
        assert_eq!(result["warning"], "warning");
    }

    #[test]
    fn completed_disposition_does_not_recheck_the_output() {
        let mut result = json!({"status": "Finished", "output_path": "result.mp4",
            "warning": "retained workspace"});
        classify(&mut result);
        assert_eq!(result["status"], "Finished");
        assert_eq!(result["output_path"], "result.mp4");
        assert_eq!(result["warning"], "retained workspace");
    }
}
