// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Output encoding, audio, bitrate, segment and finish decisions shared by the
//! video request planners.

use serde::Deserialize;
use serde_json::{json, Value};

use crate::media::video::output::options;

/// The completion widgets in their raw UI form.
#[derive(Debug, Deserialize)]
pub struct Completion {
    pub video_settings: bool,
    pub ignore_frame_rate_mode: bool,
    pub video_copy: bool,
    pub audio_copy: bool,
    pub video_bitrate: i64,
    pub video_bitrate_2mp4: i64,
    pub audio_bitrate_2mp4: i64,
    #[serde(deserialize_with = "super::command_words::deserialize")]
    pub extra_2mp4: Vec<String>,
    #[serde(deserialize_with = "super::command_words::deserialize")]
    pub video_encoder: Vec<String>,
    #[serde(deserialize_with = "super::command_words::deserialize")]
    pub audio_encoder: Vec<String>,
    pub audio_bitrate_kbps: i64,
    #[serde(deserialize_with = "super::command_words::deserialize")]
    pub pixel_format: Vec<String>,
    #[serde(deserialize_with = "super::command_words::deserialize")]
    pub extra_output: Vec<String>,
    pub audio_denoise: bool,
    pub audio_denoise_level: f64,
    pub keep_cache: bool,
    pub segment: bool,
    pub segment_duration: i64,
    pub delete_original: bool,
    pub replace_original: bool,
    pub trash_original: bool,
    pub trash_replaced: bool,
    pub output_path: bool,
    pub output_directory: String,
    pub keep_name: bool,
    pub keep_parent: bool,
    pub overwrite: bool,
    pub requested_retry: i64,
    pub forced_retry: i64,
}

/// The decided completion values, before each request places them.
pub struct Plan {
    pub conversion: Value,
    pub output_settings: Value,
    pub output_options: Value,
    pub bitrate_kbps: i64,
    pub retry_count: i64,
    pub denoise_level: Value,
    pub keep_cache: bool,
    pub segment_enabled: bool,
    pub segment_seconds: i64,
    pub segment_duration: Value,
    pub delete_original: bool,
    pub replace_original: bool,
    pub trash_original: bool,
    pub trash_replaced: bool,
    pub output_directory: Value,
    pub keep_name: bool,
    pub keep_parent: bool,
    pub overwrite: bool,
}

impl Completion {
    pub(crate) fn plan(&self) -> Plan {
        let conversion = json!({
            "enabled": self.video_settings,
            "ignore_frame_rate_mode": self.ignore_frame_rate_mode,
            "video_copy": self.video_copy,
            "audio_copy": self.audio_copy,
            "video_bitrate_kbps": self.video_bitrate_2mp4,
            "audio_bitrate_kbps": self.audio_bitrate_2mp4,
            "extra_options": self.extra_2mp4,
        });
        let output_options = json!(options::plan(&options::Settings {
            enabled: self.video_settings,
            video_encoder: self.video_encoder.clone(),
            audio_encoder: self.audio_encoder.clone(),
            audio_present: false,
            audio_bitrate_kbps: u32::try_from(self.audio_bitrate_kbps).unwrap_or(0),
            pixel_format: self.pixel_format.clone(),
            extra_options: self.extra_output.clone(),
        }));
        let output_settings = json!({
            "enabled": self.video_settings,
            "video_encoder": self.video_encoder,
            "audio_encoder": self.audio_encoder,
            "audio_bitrate_kbps": self.audio_bitrate_kbps,
            "pixel_format": self.pixel_format,
            "extra_options": self.extra_output,
        });
        Plan {
            conversion,
            output_settings,
            output_options,
            bitrate_kbps: if self.video_settings {
                self.video_bitrate
            } else {
                0
            },
            retry_count: crate::media::retry::retry_count(self.requested_retry, self.forced_retry),
            denoise_level: if self.audio_denoise {
                json!(self.audio_denoise_level)
            } else {
                Value::Null
            },
            keep_cache: self.keep_cache,
            segment_enabled: self.segment,
            segment_seconds: self.segment_duration,
            segment_duration: if self.segment {
                json!(self.segment_duration)
            } else {
                Value::Null
            },
            delete_original: self.delete_original,
            replace_original: self.replace_original,
            trash_original: self.trash_original,
            trash_replaced: self.trash_replaced,
            output_directory: if self.output_path {
                json!(self.output_directory)
            } else {
                Value::Null
            },
            keep_name: self.keep_name,
            keep_parent: self.keep_parent,
            overwrite: self.overwrite,
        }
    }
}

/// The completion half of an interpolation-only request.
pub(crate) fn request(completion: &Completion) -> Value {
    let plan = completion.plan();
    json!({
        "bitrate_kbps": plan.bitrate_kbps,
        "conversion": plan.conversion,
        "output_options": plan.output_options,
        "audio_output_options": [],
        "denoise_level": plan.denoise_level,
        "keep_cache": plan.keep_cache,
        "segment_duration": plan.segment_duration,
        "delete_original": plan.delete_original,
        "replace_original": plan.replace_original,
        "trash_original": plan.trash_original,
        "trash_replaced": plan.trash_replaced,
        "output_directory": plan.output_directory,
        "keep_name": plan.keep_name,
        "keep_parent": plan.keep_parent,
        "overwrite": plan.overwrite,
    })
}

#[cfg(test)]
mod tests {
    use super::Completion;
    use serde_json::json;
    fn completion(values: serde_json::Value) -> Completion {
        serde_json::from_value(values).expect("completion values")
    }

    fn base() -> serde_json::Value {
        json!({
            "video_settings": false, "ignore_frame_rate_mode": false,
            "video_copy": false, "audio_copy": false,
            "video_bitrate": 4000, "video_bitrate_2mp4": 3000, "audio_bitrate_2mp4": 128,
            "extra_2mp4": [], "video_encoder": [], "audio_encoder": [],
            "audio_bitrate_kbps": 96, "pixel_format": [], "extra_output": [],
            "audio_denoise": false, "audio_denoise_level": 0.5,
            "keep_cache": false, "segment": false, "segment_duration": 60,
            "delete_original": false, "replace_original": false,
            "trash_original": false, "trash_replaced": false,
            "output_path": false, "output_directory": "/out",
            "keep_name": false, "keep_parent": false, "overwrite": false,
            "requested_retry": 1, "forced_retry": 0
        })
    }

    #[test]
    fn gates_bitrate_audio_denoise_segment_and_output_directory() {
        let plan = completion(base()).plan();
        assert_eq!(plan.bitrate_kbps, 0);
        assert_eq!(plan.denoise_level, serde_json::Value::Null);
        assert!(!plan.segment_enabled);
        assert_eq!(plan.segment_seconds, 60);
        assert_eq!(plan.segment_duration, serde_json::Value::Null);
        assert_eq!(plan.output_directory, serde_json::Value::Null);
        assert_eq!(plan.retry_count, 0);
        assert_eq!(plan.output_options, json!(["-pix_fmt", "yuv420p"]));

        let enabled = completion(json!({
            "video_settings": true, "ignore_frame_rate_mode": true,
            "video_copy": false, "audio_copy": false,
            "video_bitrate": 4000, "video_bitrate_2mp4": 3000, "audio_bitrate_2mp4": 128,
            "extra_2mp4": ["-crf", "18"], "video_encoder": ["libx264"], "audio_encoder": ["aac"],
            "audio_bitrate_kbps": 96, "pixel_format": ["yuv444p"], "extra_output": [],
            "audio_denoise": true, "audio_denoise_level": 0.5,
            "keep_cache": true, "segment": true, "segment_duration": 60,
            "delete_original": true, "replace_original": false,
            "trash_original": false, "trash_replaced": false,
            "output_path": true, "output_directory": "/out",
            "keep_name": true, "keep_parent": false, "overwrite": true,
            "requested_retry": 4, "forced_retry": 2
        }))
        .plan();
        assert_eq!(enabled.bitrate_kbps, 4000);
        assert_eq!(enabled.denoise_level, json!(0.5));
        assert!(enabled.segment_enabled);
        assert_eq!(enabled.segment_duration, json!(60));
        assert_eq!(enabled.output_directory, json!("/out"));
        assert_eq!(enabled.retry_count, 5);
        assert_eq!(
            enabled.conversion,
            json!({
                "enabled": true, "ignore_frame_rate_mode": true,
                "video_copy": false, "audio_copy": false,
                "video_bitrate_kbps": 3000, "audio_bitrate_kbps": 128,
                "extra_options": ["-crf", "18"]
            })
        );
        assert_eq!(
            enabled.output_settings,
            json!({
                "enabled": true, "video_encoder": ["libx264"], "audio_encoder": ["aac"],
                "audio_bitrate_kbps": 96, "pixel_format": ["yuv444p"], "extra_options": []
            })
        );
        assert_eq!(
            enabled.output_options,
            json!(["-c:v", "libx264", "-pix_fmt", "yuv444p"])
        );
    }

    #[test]
    fn interpolation_request_omits_retries_and_gates_segments() {
        let request = super::request(&completion(base()));
        assert!(request.get("retry_count").is_none());
        assert_eq!(request["segment_duration"], serde_json::Value::Null);
        assert_eq!(request["output_directory"], serde_json::Value::Null);
        assert_eq!(request["audio_output_options"], json!([]));
        assert_eq!(request["keep_cache"], json!(false));
    }
}
