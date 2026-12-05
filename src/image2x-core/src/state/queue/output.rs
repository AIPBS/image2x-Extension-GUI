// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! The output directory a queue start was asked to write into.
//!
//! The owner sends the text it typed. This module normalises it, checks it
//! against the filesystem and names every reason a start may not proceed, in
//! the order the owner shows them.

use std::path::Path;

use serde::Deserialize;
use serde_json::{json, Value};

use crate::files::service::check_writable;

/// The output-directory toggle and the text behind it.
#[derive(Debug, Default, Deserialize)]
pub struct OutputRequest {
    #[serde(default)]
    pub enabled: bool,
    #[serde(default)]
    pub path: String,
}

impl OutputRequest {
    /// Collapse the separators an owner may type into the form engines receive.
    pub fn normalized(&self) -> String {
        let mut path = self.path.trim().replace('\\', "/").replace("//", "/");
        if path.ends_with('/') {
            path.pop();
        }
        path
    }

    /// The directory to run with, or nothing when the toggle is off or the text is empty.
    pub fn directory(&self) -> Option<String> {
        let path = self.normalized();
        (self.enabled && !path.is_empty()).then_some(path)
    }

    /// Every reason the queue may not start, in the order the owner shows them:
    /// an empty directory, an unusable one, then an empty file list.
    pub fn issues(&self, phase_counts: &[usize]) -> Vec<Value> {
        let mut issues = Vec::new();
        if self.enabled {
            if self.path.trim().is_empty() {
                issues.push(json!({"code": "empty_output_path"}));
            } else if !writable_directory(&self.normalized()) {
                issues.push(json!({"code": "invalid_output_path"}));
            }
        }
        if phase_counts.iter().all(|count| *count == 0) {
            issues.push(json!({"code": "empty_file_list"}));
        }
        issues
    }
}

fn writable_directory(path: &str) -> bool {
    let path = Path::new(path);
    path.is_dir() && check_writable(path).is_ok()
}

#[cfg(test)]
mod tests {
    use super::OutputRequest;
    use serde_json::json;

    fn enabled(path: &str) -> OutputRequest {
        OutputRequest {
            enabled: true,
            path: path.into(),
        }
    }

    #[test]
    fn separators_collapse_to_the_engine_form() {
        let cases = [
            ("  /a\\b//c/  ", "/a/b/c"),
            ("/a//b///c", "/a/b//c"),
            ("/", ""),
            ("", ""),
            ("relative/dir", "relative/dir"),
            ("C:\\images\\\\out\\", "C:/images/out"),
        ];
        for (input, expected) in cases {
            assert_eq!(
                enabled(input).normalized(),
                expected.to_owned(),
                "input {input:?}"
            );
        }
    }

    #[test]
    fn the_directory_is_only_reported_when_the_toggle_is_on() {
        let off = OutputRequest {
            enabled: false,
            path: "/tmp/out".into(),
        };
        assert_eq!(off.directory(), None);
        assert_eq!(
            enabled(" /tmp/out/ ").directory().as_deref(),
            Some("/tmp/out")
        );
        // A path that normalises to nothing is nothing to store.
        assert_eq!(enabled("   ").directory(), None);
        assert_eq!(enabled("/").directory(), None);
    }

    #[test]
    fn an_empty_directory_is_named_before_an_empty_file_list() {
        let issues = enabled("   ").issues(&[0, 0, 0]);
        assert_eq!(
            issues,
            vec![
                json!({"code": "empty_output_path"}),
                json!({"code": "empty_file_list"}),
            ]
        );
    }

    #[test]
    fn an_unusable_directory_is_named_before_an_empty_file_list() {
        let missing = std::env::temp_dir().join("image2x-output-does-not-exist");
        let issues = enabled(&missing.to_string_lossy()).issues(&[0, 0, 0]);
        assert_eq!(issues[0], json!({"code": "invalid_output_path"}));
        assert_eq!(issues[1], json!({"code": "empty_file_list"}));
    }

    #[test]
    fn a_writable_directory_and_rows_leave_nothing_to_refuse() {
        let directory = std::env::temp_dir().join(format!("image2x-output-{}", std::process::id()));
        std::fs::create_dir_all(&directory).expect("test directory");
        let issues = enabled(&directory.to_string_lossy()).issues(&[1, 0, 2]);
        assert!(issues.is_empty(), "{issues:?}");
        // A file is not a directory, even when it is writable.
        let file = directory.join("out.png");
        std::fs::write(&file, b"image").expect("test file");
        assert_eq!(
            enabled(&file.to_string_lossy()).issues(&[1, 0, 0]),
            vec![json!({"code": "invalid_output_path"})]
        );
        std::fs::remove_dir_all(&directory).expect("cleanup");
    }

    #[test]
    fn the_toggle_off_hides_the_directory_issue() {
        let off = OutputRequest {
            enabled: false,
            path: "   ".into(),
        };
        assert!(off.issues(&[1, 0, 0]).is_empty());
        assert_eq!(
            off.issues(&[0, 0, 0]),
            vec![json!({"code": "empty_file_list"})]
        );
    }
}
