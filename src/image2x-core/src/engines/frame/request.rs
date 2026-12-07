// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Legacy IFRNet argv and FPS-round planning for one frame job.

use serde::Deserialize;
use serde_json::{json, Value};

/// 8294400 pixels per UHD frame: 3840 x 2160.
const UHD_PIXELS: i64 = 8_294_400;

/// Interpret the interpolation verifier's ordered device list.
pub(crate) fn verify_devices(text: &str) -> Value {
    let text = text.trim().replace('，', ",").replace([' ', '　'], "");
    let text = text.strip_suffix(',').unwrap_or(&text);
    let mut seen = std::collections::HashSet::new();
    let ids: Vec<&str> = text.split(',')
        .filter(|id| !id.is_empty() && seen.insert(*id))
        .collect();
    json!({"ids": ids})
}

#[cfg(test)]
mod verification_tests {
    use super::verify_devices;
    use serde_json::json;

    #[test]
    fn keeps_unique_nonempty_ids_without_numeric_validation() {
        assert_eq!(verify_devices(" 0，x,0,, x, ")["ids"], json!(["0", "x"]));
        assert_eq!(verify_devices(" , ")["ids"], json!([]));
    }
}

/// The IFRNet widgets plus the inspected frame dimensions.
#[derive(Debug, Deserialize)]
pub struct Config {
    pub tta: bool,
    pub configured_uhd: bool,
    pub reduced_threads: bool,
    pub multi_gpu: bool,
    pub gpu: String,
    pub gpu_ids: String,
    pub threads: u32,
    pub model: String,
    pub width: i64,
    pub height: i64,
}

/// A configured UHD mode always wins; otherwise the first frame sets it.
fn uhd(request: &Config) -> bool {
    request.configured_uhd
        || (request.width > 0
            && request.height > 0
            && request.width.saturating_mul(request.height) >= UHD_PIXELS)
}

pub(crate) fn config(request: &Config) -> Value {
    let uhd = uhd(request);
    let mut config = String::from(" ");
    if request.tta {
        config.push_str("-x ");
    }
    if uhd {
        config.push_str("-u ");
    }
    let threads = if request.reduced_threads {
        1
    } else {
        request.threads
    };
    let gpu = request.gpu.trim();
    if !request.multi_gpu {
        if !gpu.eq_ignore_ascii_case("auto") {
            config.push_str("-g ");
            config.push_str(gpu);
            config.push(' ');
        }
        config.push_str(&format!("-j {threads}:{threads}:{threads} "));
    } else {
        let text = request.gpu_ids.trim().replace('，', ",");
        let text = text.replace([' ', '　'], "");
        let text = text.strip_suffix(',').unwrap_or(&text);
        let mut ids: Vec<&str> = Vec::new();
        for id in text.split(',').filter(|id| !id.is_empty()) {
            if !ids.contains(&id) {
                ids.push(id);
            }
        }
        if ids.is_empty() {
            config.push_str(&format!("-j {threads}:{threads}:{threads} "));
        } else {
            config.push_str("-g ");
            config.push_str(&ids.join(","));
            config.push(' ');
            let count = u32::try_from(ids.len()).unwrap_or(1);
            let each = (threads / count).max(1);
            let total = each * count;
            let workers = vec![each.to_string(); ids.len()].join(",");
            config.push_str(&format!("-j {total}:{workers}:{total} "));
        }
    }
    config.push_str("-m \"");
    config.push_str(request.model.trim());
    config.push_str("\" ");
    json!({"config": config, "uhd": uhd})
}

/// One doubling pass from the initial rate to the requested one.
#[derive(Debug, Deserialize)]
pub struct Rounds {
    pub initial: i64,
    pub maximum: i64,
    pub source: String,
    pub output: String,
}

pub(crate) fn rounds(request: &Rounds) -> Value {
    let mut rounds = Vec::new();
    let mut current = request.initial;
    while current > 0 && current <= request.maximum {
        let source = if current == request.initial {
            request.source.clone()
        } else {
            format!("{}_{}", request.output, current / 2)
        };
        let output = if current == request.maximum {
            request.output.clone()
        } else {
            format!("{}_{current}", request.output)
        };
        rounds.push(json!({
            "source": source,
            "output": output,
            "final": current == request.maximum,
            "cleanup_source": source != request.source,
        }));
        current = match current.checked_mul(2) {
            Some(next) => next,
            None => break,
        };
    }
    json!({"rounds": rounds})
}

#[cfg(test)]
mod tests {
    use super::{config, rounds, Config, Rounds};
    use serde_json::{json, Value};

    fn config_values() -> Value {
        json!({
            "tta": true, "configured_uhd": false, "reduced_threads": false,
            "multi_gpu": false, "gpu": "0", "gpu_ids": "", "threads": 4,
            "model": "IFRNet_Vimeo90K", "width": 1920, "height": 1080
        })
    }

    #[test]
    fn builds_single_and_multi_gpu_configs() {
        let single: Config = serde_json::from_value(config_values()).expect("values");
        assert_eq!(
            config(&single),
            json!({"config": " -x -g 0 -j 4:4:4 -m \"IFRNet_Vimeo90K\" ", "uhd": false})
        );

        let mut multi: Config = serde_json::from_value(config_values()).expect("values");
        multi.multi_gpu = true;
        multi.gpu_ids = "0，1, 0,".into();
        multi.threads = 5;
        assert_eq!(
            config(&multi),
            json!({"config": " -x -g 0,1 -j 4:2,2:4 -m \"IFRNet_Vimeo90K\" ", "uhd": false})
        );
    }

    #[test]
    fn detects_uhd_from_configured_mode_or_pixels() {
        let mut request: Config = serde_json::from_value(config_values()).expect("values");
        request.width = 3840;
        request.height = 2400;
        assert_eq!(config(&request)["uhd"], json!(true));
        assert!(config(&request)["config"]
            .as_str()
            .is_some_and(|config| config.contains("-u ")));
        request.configured_uhd = true;
        request.width = 0;
        assert_eq!(config(&request)["uhd"], json!(true));
        request.reduced_threads = true;
        assert!(config(&request)["config"]
            .as_str()
            .is_some_and(|config| config.contains("-j 1:1:1 ")));
    }

    #[test]
    fn names_every_round_and_flags_intermediate_sources() {
        let request = Rounds {
            initial: 2,
            maximum: 8,
            source: "/in".into(),
            output: "/out".into(),
        };
        assert_eq!(
            rounds(&request),
            json!({"rounds": [
                {"source": "/in", "output": "/out_2", "final": false, "cleanup_source": false},
                {"source": "/out_2", "output": "/out_4", "final": false, "cleanup_source": true},
                {"source": "/out_4", "output": "/out", "final": true, "cleanup_source": true}
            ]})
        );
        let unreachable = Rounds {
            initial: 4,
            maximum: 2,
            source: "/in".into(),
            output: "/out".into(),
        };
        assert_eq!(rounds(&unreachable), json!({"rounds": []}));
    }
}
