//! Snapshot-checked terminal disposition for an owned video workspace.

use std::fs;
use std::io::{self, Read};
use std::path::{Path, PathBuf};
use std::time::Instant;

use serde_json::{json, Value};

use crate::files::file_movement::Movement;

fn same_bytes(source: &Path, snapshot: &Path, deadline: Instant) -> io::Result<bool> {
    let mut left = fs::File::open(source)?;
    let mut right = fs::File::open(snapshot)?;
    if !left.metadata()?.is_file() || !right.metadata()?.is_file() {
        return Err(io::Error::other(
            "video source and snapshot must be regular files",
        ));
    }
    let mut a = [0u8; 65536];
    let mut b = [0u8; 65536];
    loop {
        if Instant::now() >= deadline {
            return Err(io::Error::other("video source comparison timed out"));
        }
        let count = left.read(&mut a)?;
        let mut filled = 0;
        while filled < count {
            let n = right.read(&mut b[filled..count])?;
            if n == 0 {
                return Ok(false);
            }
            filled += n;
        }
        if a[..count] != b[..count] {
            return Ok(false);
        }
        if count == 0 {
            return Ok(right.read(&mut b[..1])? == 0);
        }
    }
}

fn restore(source: &Path, captured: &Path, error: io::Error) -> io::Error {
    if captured.exists() {
        match fs::hard_link(captured, source) {
            Ok(()) => io::Error::other(format!(
                "{error}; source restored; recovery retained at {}",
                captured.display()
            )),
            Err(_) => io::Error::other(format!(
                "{error}; source recovery retained at {}",
                captured.display()
            )),
        }
    } else {
        io::Error::other(format!("{error}; inspect replacement recovery and output"))
    }
}

pub(super) fn finish(
    id: &str,
    operation: Movement,
    snapshot: &Path,
    workspace: &Path,
    deadline: Instant,
) -> io::Result<Value> {
    let intent = json!({"operation": serde_json::to_value(&operation)?, "snapshot": snapshot});
    let Movement::FinishImage {
        original,
        output,
        delete_original,
        replace_original,
        trash_original,
        trash_replaced,
        output_directory,
        keep_name,
        keep_parent,
        overwrite,
    } = operation
    else {
        return Err(io::Error::other("invalid video disposition"));
    };
    let source = PathBuf::from(&original);
    let captured = workspace.join("source-recovery");
    let mut published = None;
    let result = super::execute(Some(id), &original, intent, Some(&captured), || {
        if !fs::symlink_metadata(&source)?.file_type().is_file()
            || !fs::symlink_metadata(&output)?.file_type().is_file()
        {
            return Err(io::Error::other(
                "video source and output must be regular files",
            ));
        }
        if captured.try_exists()? {
            return Err(io::Error::other("video source recovery already exists"));
        }
        let replacement_target = if replace_original {
            Some(
                crate::files::file_naming::replacement_name(&original, &output)?["path"]
                    .as_str()
                    .ok_or_else(|| io::Error::other("replacement name unavailable"))?
                    .to_owned(),
            )
        } else {
            None
        };
        fs::rename(&source, &captured)?;
        let mut replacement_recovery = None;
        let action = (|| -> io::Result<Value> {
            fs::File::open(workspace)?.sync_all()?;
            fs::File::open(source.parent().unwrap_or(Path::new(".")))?.sync_all()?;
            if !same_bytes(&captured, snapshot, deadline)? {
                return Err(io::Error::other("video source changed during processing"));
            }
            let captured_text = captured
                .to_str()
                .ok_or_else(|| io::Error::other("invalid recovery path"))?;
            let mut final_output = output.clone();
            if replace_original {
                let target = replacement_target
                    .ok_or_else(|| io::Error::other("replacement name unavailable"))?;
                let protect = Path::new(&target) == source;
                let recovery = crate::files::file_replace::replace_captured(
                    captured_text,
                    &output,
                    &target,
                    trash_replaced,
                    protect,
                )
                .map_err(|error| {
                    io::Error::other(format!("{error}; inspect replacement output at {target}"))
                })?;
                replacement_recovery = Some(recovery.to_string_lossy().into_owned());
                final_output = target;
                published = Some(final_output.clone());
            } else if delete_original && trash_original {
                let trash_copy = workspace.join("source-trash");
                fs::hard_link(&captured, &trash_copy)?;
                crate::files::file_service::execute(
                    &crate::files::file_service::FileOperation::Trash {
                        path: trash_copy.to_string_lossy().into_owned(),
                    },
                )
                .map_err(|error| io::Error::other(format!("video trash failed: {error}")))?;
            }
            if let Some(directory) = output_directory {
                let movable = if replace_original {
                    let folder = workspace.join("replacement-output");
                    fs::create_dir(&folder)?;
                    let name = Path::new(&output)
                        .file_name()
                        .ok_or_else(|| io::Error::other("invalid video output name"))?;
                    let copy = folder.join(name);
                    fs::copy(&final_output, &copy)?;
                    fs::File::open(&copy)?.sync_all()?;
                    copy.to_string_lossy().into_owned()
                } else {
                    output.clone()
                };
                let mut target_dir = PathBuf::from(&directory);
                if keep_parent {
                    if let Some(name) = source.parent().and_then(Path::file_name) {
                        target_dir.push(name.to_string_lossy().replace(':', " Drive"));
                    }
                }
                let output_name = Path::new(&movable)
                    .file_name()
                    .and_then(|name| name.to_str())
                    .ok_or_else(|| io::Error::other("invalid video output name"))?;
                let original_name = source
                    .file_name()
                    .and_then(|name| name.to_str())
                    .ok_or_else(|| io::Error::other("invalid video source name"))?;
                let target_name = if keep_name {
                    format!(
                        "{}.{}",
                        original_name.rsplit_once('.').map_or("", |(base, _)| base),
                        output_name.rsplit_once('.').map_or("", |(_, ext)| ext)
                    )
                } else {
                    output_name.to_owned()
                };
                let target_dir =
                    fs::canonicalize(&target_dir).unwrap_or(std::path::absolute(&target_dir)?);
                let source_dir = fs::canonicalize(source.parent().unwrap_or(Path::new(".")))?;
                let protects_source = target_dir.join(target_name)
                    == source_dir.join(
                        source
                            .file_name()
                            .ok_or_else(|| io::Error::other("invalid video source name"))?,
                    );
                let moved = crate::files::file_movement::execute(Movement::Output {
                    output: movable,
                    source: original.clone(),
                    directory,
                    keep_name,
                    keep_parent,
                    overwrite: overwrite && !protects_source,
                })?;
                final_output = moved["path"]
                    .as_str()
                    .ok_or_else(|| io::Error::other("output path unavailable"))?
                    .to_owned();
                published = Some(final_output.clone());
                if replace_original {
                    fs::remove_dir(workspace.join("replacement-output"))?;
                }
            }
            Ok(
                json!({"status": "Finished, original file deleted", "output_path": final_output,
                "recovery": replacement_recovery}),
            )
        })();
        action.map_err(|error| {
            let error = match &replacement_recovery {
                Some(path) => {
                    io::Error::other(format!("{error}; replacement recovery retained at {path}"))
                }
                None => error,
            };
            restore(&source, &captured, error)
        })
    });
    result.map_err(|error| match published {
        Some(path) => io::Error::other(format!("{error}; completed video may be at {path}")),
        None => error,
    })
}
