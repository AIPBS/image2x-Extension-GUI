// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Anime4K device list text: editor cleanup, verification rows and the
//! platform/device pairs an engine pass receives.

use std::collections::HashSet;

use serde::Serialize;

use crate::engines::selection::Gpu;

#[derive(Debug, Serialize)]
pub struct Entry {
    /// The configured entry as the user wrote it.
    pub text: String,
    pub platform: String,
    pub device: String,
    pub valid: bool,
}

#[derive(Debug, Serialize)]
pub struct Devices {
    /// The text the editor keeps after removing unsupported characters.
    pub normalized: String,
    /// The verification rows, numbered in this order.
    pub entries: Vec<Entry>,
    /// One entry per pass device; a malformed entry falls back to platform 0.
    pub devices: Vec<Gpu>,
    pub empty: bool,
}

fn compact(raw: &str) -> String {
    raw.trim()
        .replace('：', ":")
        .replace('，', ",")
        .replace([' ', '\u{3000}'], "")
}

/// Removes unsupported characters the way the editor always has: one pass over
/// the shrinking text, so a character right after a removed one survives.
fn sanitize(compact: &str) -> String {
    let mut chars: Vec<char> = compact.chars().collect();
    let mut index = 0;
    while index < chars.len() {
        if !matches!(chars[index], '0'..='9' | ':' | ',') {
            chars.remove(index);
        }
        index += 1;
    }
    chars.into_iter().collect()
}

fn entries(normalized: &str) -> Vec<Entry> {
    let mut seen = HashSet::new();
    normalized
        .split(':')
        .filter(|entry| !entry.is_empty())
        .filter(|entry| seen.insert((*entry).to_owned()))
        .map(|entry| {
            let pair: Vec<&str> = entry.split(',').filter(|part| !part.is_empty()).collect();
            let valid = pair.len() == 2;
            Entry {
                text: entry.to_owned(),
                platform: if valid {
                    pair[0].trim().to_owned()
                } else {
                    String::new()
                },
                device: if valid {
                    pair[1].trim().to_owned()
                } else {
                    String::new()
                },
                valid,
            }
        })
        .collect()
}

fn devices(raw: &str) -> Vec<Gpu> {
    let mut seen = HashSet::new();
    compact(raw)
        .split(':')
        .filter(|entry| !entry.is_empty())
        .filter(|entry| seen.insert((*entry).to_owned()))
        .map(|entry| {
            let pair: Vec<&str> = entry.split(',').filter(|part| !part.is_empty()).collect();
            let valid = pair.len() == 2;
            Gpu {
                id: if valid {
                    pair[0].trim().to_owned()
                } else {
                    "0".into()
                },
                tile: if valid {
                    pair[1].trim().to_owned()
                } else {
                    "0".into()
                },
                enabled: true,
            }
        })
        .collect()
}

pub fn parse(text: &str) -> Devices {
    let normalized = sanitize(&compact(text));
    let entries = entries(&normalized);
    Devices {
        empty: entries.is_empty(),
        devices: devices(text),
        normalized,
        entries,
    }
}

#[cfg(test)]
mod tests {
    use super::parse;

    #[test]
    fn the_editor_keeps_supported_characters() {
        assert_eq!(parse(" 0,1 ： 2,3 ").normalized, "0,1:2,3");
        assert_eq!(parse(" 0,1 ： 2,3 ").entries.len(), 2);
        // The single pass skips the character after a removed one.
        assert_eq!(parse("1ab2").normalized, "1b2");
        assert_eq!(parse("1a2b").normalized, "12");
    }

    #[test]
    fn verification_rows_report_malformed_entries() {
        let parsed = parse("0,1:bad:0,1:2,3,4");
        assert_eq!(parsed.entries.len(), 3);
        assert!(parsed.entries[0].valid);
        assert_eq!(parsed.entries[0].platform, "0");
        assert_eq!(parsed.entries[0].device, "1");
        assert!(!parsed.entries[1].valid);
        assert!(!parsed.entries[2].valid);
        assert!(!parsed.empty);
        assert!(parse(" ").empty);
        assert!(parse(":").entries.is_empty());
    }

    #[test]
    fn pass_devices_fall_back_to_platform_zero() {
        let parsed = parse("0,1:1,2:bad");
        let pairs: Vec<(&str, &str)> = parsed
            .devices
            .iter()
            .map(|gpu| (gpu.id.as_str(), gpu.tile.as_str()))
            .collect();
        assert_eq!(pairs, [("0", "1"), ("1", "2"), ("0", "0")]);
        assert!(parsed.devices.iter().all(|gpu| gpu.enabled));
        assert!(parse("").devices.is_empty());
    }
}
