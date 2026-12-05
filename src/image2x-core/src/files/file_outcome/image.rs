//! Durable post-publication policy for still images.
use crate::files::file_movement::{self, Movement};
use crate::files::file_service::{self, FileOperation};
use serde_json::{json, Value};
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

pub(super) fn finish(id: Option<&str>, operation: Movement) -> io::Result<Value> {
    let intent = serde_json::to_value(&operation)?;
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
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid image outcome",
        ));
    };
    if !delete_original && !replace_original && output_directory.is_none() {
        validate_output(&output)?;
        return Ok(json!({"status":"Finished", "output_path": output}));
    }
    let identity = super::valid_id(id)?;
    let parent = std::path::absolute(&original)?
        .parent()
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid original path"))?
        .to_path_buf();
    let recovery: Option<PathBuf> = (delete_original && !replace_original)
        .then(|| parent.join(format!(".image2x-recovery-{identity}")));
    super::execute(id, &original, intent, recovery.as_deref(), || {
        // Replayed receipts bypass this check because a completed move may
        // already have consumed the original output path.
        validate_output(&output)?;
        let source = Path::new(&original);
        let result = Path::new(&output);
        let mut replacement_recovery = None;
        let mut replacement_path = None;
        if replace_original {
            replacement_path = Some(
                crate::files::file_naming::replacement_name(&original, &output)?["path"]
                    .as_str()
                    .ok_or_else(|| io::Error::other("replacement path unavailable"))?
                    .to_owned(),
            );
            let value = file_movement::execute(Movement::ReplaceOriginal {
                original: original.clone(),
                output: output.clone(),
                trash: trash_replaced,
            })?;
            replacement_recovery = value
                .get("recovery")
                .and_then(Value::as_str)
                .map(str::to_owned);
        } else if delete_original {
            let recovery = recovery
                .as_ref()
                .ok_or_else(|| io::Error::other("missing image recovery"))?;
            if trash_original {
                crate::files::file_delete::validate(source, result)?;
                fs::hard_link(source, recovery)?;
                fs::File::open(recovery)?.sync_all()?;
                fs::File::open(&parent)?.sync_all()?;
                file_service::execute(&FileOperation::Trash {
                    path: original.clone(),
                })
                .map_err(|error| {
                    io::Error::other(format!(
                        "{error}; recovery retained at {}",
                        recovery.display()
                    ))
                })?;
            } else {
                crate::files::file_delete::remove(source, result, recovery)?;
            }
        }
        let mut final_output = output.clone();
        if let Some(directory) = output_directory {
            if replace_original {
                // Replacement consumes the engine output. Move a private copy
                // so an output-folder choice never removes the new original.
                let staging = parent.join(format!(".image2x-output-{identity}"));
                let mut builder = fs::DirBuilder::new();
                #[cfg(unix)]
                {
                    use std::os::unix::fs::DirBuilderExt;
                    builder.mode(0o700);
                }
                builder.create(&staging).map_err(|error| {
                    io::Error::other(format!(
                        "output staging failed: {error}; replacement recovery retained at {}",
                        replacement_recovery.as_deref().unwrap_or("unavailable")
                    ))
                })?;
                let name = Path::new(&output).file_name().ok_or_else(|| {
                    io::Error::other(format!(
                        "output filename unavailable; staging retained at {}",
                        staging.display()
                    ))
                })?;
                let copy = staging.join(name);
                let replacement = replacement_path
                    .as_ref()
                    .ok_or_else(|| io::Error::other("replacement path unavailable"))?;
                let moved = (|| {
                    fs::copy(replacement, &copy)?;
                    fs::File::open(&copy)?.sync_all()?;
                    let copy_text = copy.to_str().ok_or_else(|| io::Error::other("output path is not UTF-8"))?;
                    file_movement::execute(Movement::Output {
                        output: copy_text.to_owned(), source: original.clone(), directory,
                        keep_name, keep_parent, overwrite,
                    })
                })().map_err(|error| io::Error::other(format!(
                    "output move failed: {error}; staging retained at {}; replacement recovery retained at {}",
                    staging.display(), replacement_recovery.as_deref().unwrap_or("unavailable")
                )))?;
                final_output = moved["path"]
                    .as_str()
                    .ok_or_else(|| io::Error::other("output path unavailable"))?
                    .to_owned();
                fs::remove_dir(&staging).map_err(|error| {
                    io::Error::other(format!(
                        "output moved; staging retained at {}: {error}",
                        staging.display()
                    ))
                })?;
            } else {
                if !delete_original {
                    protect_original(
                        &original,
                        &output,
                        &directory,
                        keep_name,
                        keep_parent,
                        overwrite,
                    )?;
                }
                let moved = file_movement::execute(Movement::Output {
                    output: output.clone(),
                    source: original.clone(),
                    directory,
                    keep_name,
                    keep_parent,
                    overwrite,
                })
                .map_err(|error| match &recovery {
                    Some(path) => io::Error::other(format!(
                        "output move failed: {error}; recovery retained at {}",
                        path.display()
                    )),
                    None => error,
                })?;
                final_output = moved["path"]
                    .as_str()
                    .ok_or_else(|| io::Error::other("output path unavailable"))?
                    .to_owned();
            }
        } else if replace_original {
            final_output =
                replacement_path.ok_or_else(|| io::Error::other("replacement path unavailable"))?;
        }
        Ok(json!({
            "status": if delete_original || replace_original {
                "Finished, original file deleted"
            } else { "Finished" },
            "output_path": final_output, "warning": Value::Null,
            "recovery": replacement_recovery,
        }))
    })
}

fn validate_output(output: &str) -> io::Result<()> {
    if output.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "image output path is empty",
        ));
    }
    if !fs::metadata(output)?.is_file() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "image output is not a file",
        ));
    }
    Ok(())
}

fn protect_original(
    original: &str,
    output: &str,
    directory: &str,
    keep_name: bool,
    keep_parent: bool,
    overwrite: bool,
) -> io::Result<()> {
    let source = Path::new(original);
    let source_path = match fs::canonicalize(source) {
        Ok(path) => Some(path),
        Err(error) if error.kind() == io::ErrorKind::NotFound => None,
        Err(error) => return Err(error),
    };
    let output_path = match fs::canonicalize(output) {
        Ok(path) => Some(path),
        Err(error) if error.kind() == io::ErrorKind::NotFound => None,
        Err(error) => return Err(error),
    };
    if source_path.is_some() && source_path == output_path {
        return Err(io::Error::other(
            "image output aliases the original; it was not moved",
        ));
    }
    if !overwrite {
        return Ok(());
    }
    let mut folder = PathBuf::from(directory);
    if keep_parent {
        if let Some(name) = source.parent().and_then(Path::file_name) {
            folder.push(name.to_string_lossy().replace(':', " Drive"));
        }
    }
    let output_name = Path::new(output)
        .file_name()
        .and_then(|name| name.to_str())
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid output filename"))?;
    let target_name = if keep_name {
        let source_name = source
            .file_name()
            .and_then(|name| name.to_str())
            .ok_or_else(|| {
                io::Error::new(io::ErrorKind::InvalidInput, "invalid original filename")
            })?;
        let base = source_name.rsplit_once('.').map_or("", |(base, _)| base);
        let extension = output_name
            .rsplit_once('.')
            .map_or("", |(_, extension)| extension);
        format!("{base}.{extension}")
    } else {
        output_name.to_owned()
    };
    let target = folder.join(target_name);
    let target = match fs::canonicalize(&target) {
        Ok(path) => Some(path),
        Err(error) if error.kind() == io::ErrorKind::NotFound => None,
        Err(error) => return Err(error),
    };
    if source_path.is_some() && source_path == target {
        return Err(io::Error::other(
            "output destination is the original image; it was not overwritten",
        ));
    }
    Ok(())
}
