// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! One-pass animated-PNG scan for the preflight's candidate image rows.
//!
//! The owner used to ask once per row; the same classification now runs over
//! the whole list in one request and stops at the first row that is not an
//! animated PNG, exactly like the old loop.

use std::path::Path;

use serde::{Deserialize, Serialize};

#[derive(Debug, Deserialize)]
pub struct Row {
    #[serde(default)]
    pub path: String,
    /// The owner has a row here; a missing row counts as still without a probe.
    #[serde(default)]
    pub present: bool,
    #[serde(default)]
    pub run: bool,
}

#[derive(Debug, Deserialize)]
pub struct Request {
    /// The video validation applies each row's run flag.
    #[serde(default)]
    pub enabled: bool,
    #[serde(default)]
    pub rows: Vec<Row>,
}

#[derive(Debug, Serialize)]
pub struct Scanned {
    pub path: String,
    pub animated: bool,
    /// The row could not be inspected; the owner reports it as a failed check.
    pub error: bool,
}

#[derive(Debug, Serialize)]
pub struct Scan {
    /// The inspected rows, in order, up to the first still or failed row.
    pub rows: Vec<Scanned>,
    /// At least one inspected row is an animated PNG.
    pub any_animated: bool,
    /// The candidate list contains a still image (or nothing animated to skip).
    pub any_still: bool,
}

/// Classify the scheduled rows in order.
pub fn scan(request: &Request) -> Scan {
    scan_inner(request, || false).0
}

pub(crate) fn scan_cancellable(
    request: &Request,
    cancelled: impl FnMut() -> bool,
) -> Result<Scan, String> {
    let (result, stopped) = scan_inner(request, cancelled);
    if stopped {
        Err("queue startup cancelled".into())
    } else {
        Ok(result)
    }
}

fn scan_inner(request: &Request, mut cancelled: impl FnMut() -> bool) -> (Scan, bool) {
    let mut rows = Vec::new();
    let mut any_animated = false;
    let mut any_still = false;
    for row in &request.rows {
        if cancelled() {
            return (
                Scan {
                    rows,
                    any_animated,
                    any_still,
                },
                true,
            );
        }
        if request.enabled && !row.run {
            continue;
        }
        if !row.present {
            rows.push(Scanned {
                path: row.path.clone(),
                animated: false,
                error: false,
            });
            any_still = true;
            break;
        }
        match crate::media::animation::detect(Path::new(&row.path)) {
            Ok(true) => {
                any_animated = true;
                rows.push(Scanned {
                    path: row.path.clone(),
                    animated: true,
                    error: false,
                });
            }
            Ok(false) => {
                rows.push(Scanned {
                    path: row.path.clone(),
                    animated: false,
                    error: false,
                });
                any_still = true;
                break;
            }
            Err(_) => {
                rows.push(Scanned {
                    path: row.path.clone(),
                    animated: false,
                    error: true,
                });
                any_still = true;
                break;
            }
        }
    }
    (
        Scan {
            rows,
            any_animated,
            any_still,
        },
        false,
    )
}

#[cfg(test)]
mod tests {
    use super::{scan, Request, Row};
    use std::path::{Path, PathBuf};

    fn directory(name: &str) -> PathBuf {
        let path = std::env::temp_dir().join(format!("image2x-scan-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir_all(&path).expect("temporary scan directory");
        path
    }

    fn write(path: &Path, bytes: &[u8]) {
        std::fs::write(path, bytes).expect("fixture file");
    }

    fn animated(path: &Path) {
        let mut bytes = b"\x89PNG\r\n\x1a\n".to_vec();
        bytes.extend([0, 0, 0, 0]);
        bytes.extend(b"acTL");
        write(path, &bytes);
    }

    fn still(path: &Path) {
        let mut bytes = b"\x89PNG\r\n\x1a\n".to_vec();
        bytes.extend([0, 0, 0, 0]);
        bytes.extend(b"IDAT");
        write(path, &bytes);
    }

    #[test]
    fn an_empty_candidate_list_is_not_still() {
        let scan = scan(&Request {
            enabled: false,
            rows: Vec::new(),
        });
        assert!(scan.rows.is_empty());
        assert!(!scan.any_animated);
        assert!(!scan.any_still);
    }

    #[test]
    fn a_fully_skipped_list_is_not_still() {
        // The owner no longer decides whether a scan is needed; this is its answer
        // when the video validation leaves no row to inspect.
        let scan = scan(&Request {
            enabled: true,
            rows: vec![
                Row {
                    path: "skipped.png".into(),
                    present: true,
                    run: false,
                },
                Row {
                    path: "also-skipped.png".into(),
                    present: true,
                    run: false,
                },
            ],
        });
        assert!(scan.rows.is_empty());
        assert!(!scan.any_animated);
        assert!(!scan.any_still);
    }

    #[test]
    fn animation_runs_until_the_first_still_row() {
        let root = directory("order");
        let first = root.join("first.png");
        let second = root.join("second.png");
        let third = root.join("third.png");
        animated(&first);
        still(&second);
        animated(&third);
        let scan = scan(&Request {
            enabled: false,
            rows: vec![
                Row {
                    path: first.to_string_lossy().into_owned(),
                    present: true,
                    run: true,
                },
                Row {
                    path: second.to_string_lossy().into_owned(),
                    present: true,
                    run: true,
                },
                Row {
                    path: third.to_string_lossy().into_owned(),
                    present: true,
                    run: true,
                },
            ],
        });
        assert_eq!(scan.rows.len(), 2);
        assert!(scan.rows[0].animated);
        assert!(!scan.rows[1].animated);
        assert!(scan.any_animated);
        assert!(scan.any_still);
    }

    #[test]
    fn only_scheduled_rows_are_inspected() {
        let root = directory("scheduled");
        let skipped = root.join("skipped.png");
        let inspected = root.join("inspected.png");
        still(&skipped);
        animated(&inspected);
        let scan = scan(&Request {
            enabled: true,
            rows: vec![
                Row {
                    path: skipped.to_string_lossy().into_owned(),
                    present: true,
                    run: false,
                },
                Row {
                    path: inspected.to_string_lossy().into_owned(),
                    present: true,
                    run: true,
                },
            ],
        });
        assert_eq!(scan.rows.len(), 1);
        assert!(scan.rows[0].animated);
        assert!(scan.any_animated);
        assert!(!scan.any_still);
    }

    #[test]
    fn a_missing_row_is_still_and_a_failed_probe_is_reported() {
        let root = directory("missing");
        let missing = scan(&Request {
            enabled: false,
            rows: vec![Row {
                path: root.join("absent.png").to_string_lossy().into_owned(),
                present: false,
                run: true,
            }],
        });
        assert!(missing.any_still);
        assert!(!missing.rows[0].error);
        let failed = scan(&Request {
            enabled: false,
            rows: vec![Row {
                path: root.join("absent.png").to_string_lossy().into_owned(),
                present: true,
                run: true,
            }],
        });
        assert!(failed.any_still);
        assert!(failed.rows[0].error);
        assert!(!failed.rows[0].animated);
    }

    #[test]
    fn a_non_png_file_is_still_without_an_error() {
        let root = directory("non-png");
        let photo = root.join("photo.jpg");
        write(&photo, b"not a png");
        let scan = scan(&Request {
            enabled: false,
            rows: vec![Row {
                path: photo.to_string_lossy().into_owned(),
                present: true,
                run: true,
            }],
        });
        assert!(scan.any_still);
        assert!(!scan.rows[0].error);
        assert!(!scan.rows[0].animated);
    }
}
