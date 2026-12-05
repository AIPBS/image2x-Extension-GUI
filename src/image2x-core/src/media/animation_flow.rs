//! Planning and completion of animation jobs around the model callback.
use crate::files::file_movement::{self, Movement};
use crate::files::file_service::{self, FileOperation};
use crate::image::image_media;
use crate::image::image_media_request::ImageMediaRequest;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Deserialize, Serialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum AnimationFlow {
    Plan {
        source: String,
        scale: f64,
        scale_label: String,
        denoise: i32,
        custom_width: Option<i32>,
        custom_height: Option<i32>,
    },
    Geometry {
        source: String,
        scale: i32,
        custom_width: Option<i32>,
        custom_height: Option<i32>,
        overscaled: bool,
        aspect: String,
        gif: bool,
    },
    Cleanup {
        source: String,
        workspace: String,
    },
    Finish {
        source: String,
        workspace: String,
        interrupted: bool,
        scaled: bool,
        delete_original: bool,
        replace_original: bool,
        trash_original: bool,
        trash_replaced: bool,
        output_directory: Option<String>,
        keep_name: bool,
        keep_parent: bool,
        overwrite: bool,
        result: String,
    },
}

fn source_location(source: &str) -> Result<(PathBuf, String, String), String> {
    if source.is_empty() {
        return Err("animation source is empty".into());
    }
    let input = Path::new(source);
    let path = if input.is_absolute() {
        input.to_path_buf()
    } else {
        std::env::current_dir()
            .map_err(|e| format!("current directory: {e}"))?
            .join(input)
    };
    let name = path
        .file_name()
        .and_then(|v| v.to_str())
        .ok_or("animation filename is invalid")?;
    let (base, ext) = name.rsplit_once('.').unwrap_or(("", ""));
    Ok((path.clone(), base.into(), ext.into()))
}
fn source_info(source: &str) -> Result<(PathBuf, String, String), String> {
    let info = source_location(source)?;
    if !info.0.is_file() {
        return Err("animation source is not a file".into());
    }
    Ok(info)
}
fn paths(
    source: &Path,
    base: &str,
    ext: &str,
    workspace: &str,
) -> Result<(PathBuf, PathBuf), String> {
    if workspace.is_empty()
        || !workspace
            .bytes()
            .all(|byte| byte.is_ascii_digit() || byte == b'-')
    {
        return Err("invalid animation workspace".into());
    }
    let dir = source
        .parent()
        .ok_or("animation source directory is missing")?;
    Ok((
        dir.join(format!("{base}_{ext}_splitFramesFolder_W2xEX_{workspace}")),
        dir.join(format!("{base}_{ext}_scaledFramesFolder_W2xEX_{workspace}")),
    ))
}
fn dimensions(id: &str, source: &str, application_directory: &Path) -> Result<(i32, i32), String> {
    let value = image_media::run(
        &format!("{id}-dimensions"),
        ImageMediaRequest::Inspect {
            input_path: source.into(),
        },
        application_directory,
    )?;
    let w = value["width"]
        .as_i64()
        .and_then(|v| i32::try_from(v).ok())
        .ok_or("invalid image width")?;
    let h = value["height"]
        .as_i64()
        .and_then(|v| i32::try_from(v).ok())
        .ok_or("invalid image height")?;
    Ok((w, h))
}
fn fractional(
    id: &str,
    source: &str,
    scale: f64,
    application_directory: &Path,
) -> Result<(i32, i32), String> {
    let (w, h) = dimensions(id, source, application_directory)?;
    let w = (w as f64 * scale).round();
    let h = (h as f64 * scale).round();
    if w < 1.0 || h < 1.0 || w > i32::MAX as f64 || h > i32::MAX as f64 {
        return Err("invalid animation resolution".into());
    }
    Ok((w as i32, h as i32))
}
fn remove_dir(path: &Path) -> Result<(), String> {
    match fs::remove_dir_all(path) {
        Ok(()) => Ok(()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(format!("animation cache cleanup: {e}")),
    }
}
fn cleanup_workspace(split: &Path, scaled: &Path) -> Result<(), String> {
    let split_result = remove_dir(split);
    let scaled_result = remove_dir(scaled);
    split_result?;
    scaled_result
}
fn trash(path: &Path) -> Result<(), String> {
    file_service::execute(&FileOperation::Trash {
        path: path.to_string_lossy().into_owned(),
    })
    .map_err(|e| format!("trash original: {e}"))?;
    Ok(())
}
fn replace(source: &Path, output: &Path, recycle: bool) -> Result<PathBuf, String> {
    let source = source.to_str().ok_or("invalid animation source path")?;
    let output = output.to_str().ok_or("invalid animation output path")?;
    crate::files::file_replace::replace(source, output, source, recycle)
        .map_err(|error| format!("replace original: {error}"))
}
fn uuid() -> u128 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default()
        .as_nanos()
}

pub(crate) fn run(
    id: &str,
    request: AnimationFlow,
    application_directory: &Path,
) -> Result<Value, String> {
    match request {
        AnimationFlow::Plan {
            source,
            scale,
            scale_label,
            denoise,
            custom_width,
            custom_height,
        } => {
            if !scale.is_finite() || scale <= 0.0 || scale_label.contains(['/', '\\']) {
                return Err("invalid animation scale".into());
            }
            let (source_path, base, ext) = source_info(&source)?;
            let workspace = format!("{}-{}", std::process::id(), uuid());
            let (split, scaled) = paths(&source_path, &base, &ext, &workspace)?;
            let custom = match (custom_width, custom_height) {
                (Some(w), Some(h)) if w > 0 && h > 0 => Some((w, h)),
                (None, None) => None,
                _ => return Err("invalid custom animation resolution".into()),
            };
            let temporary = if custom.is_none() && scale != scale.round() {
                Some(fractional(id, &source, scale, application_directory)?)
            } else {
                None
            };
            let suffix = custom
                .map(|(w, h)| format!("{w}x{h}"))
                .unwrap_or_else(|| format!("{scale_label}x"));
            let result = source_path
                .parent()
                .ok_or("animation directory missing")?
                .join(format!("{base}_{suffix}_{denoise}n_W2xEX.{ext}"));
            fs::create_dir(&split).map_err(|e| format!("reserve animation workspace: {e}"))?;
            if let Err(e) = fs::create_dir(&scaled) {
                let _ = fs::remove_dir(&split);
                return Err(format!("reserve animation workspace: {e}"));
            }
            Ok(
                json!({"split": split, "scaled": scaled, "workspace": workspace, "result": result, "temporary_width": temporary.map(|v| v.0), "temporary_height": temporary.map(|v| v.1)}),
            )
        }
        AnimationFlow::Geometry {
            source,
            scale,
            custom_width,
            custom_height,
            overscaled,
            aspect,
            gif,
        } => {
            let geometry = match (custom_width, custom_height) {
                (Some(w), Some(h)) if w > 0 && h > 0 => {
                    if !gif || aspect == "ignore" {
                        format!("{w}x{h}!")
                    } else if aspect == "fit" {
                        format!("{w}x{h}")
                    } else if aspect == "expand" {
                        if w > h {
                            w.to_string()
                        } else {
                            format!("x{h}")
                        }
                    } else {
                        return Err("invalid aspect mode".into());
                    }
                }
                (None, None) if overscaled && scale > 0 => {
                    let (w, h) = dimensions(id, &source, application_directory)?;
                    format!(
                        "{}x{}!",
                        w.checked_mul(scale).ok_or("width overflow")?,
                        h.checked_mul(scale).ok_or("height overflow")?
                    )
                }
                (None, None) => String::new(),
                _ => return Err("invalid custom animation resolution".into()),
            };
            Ok(json!({"geometry": geometry}))
        }
        AnimationFlow::Cleanup { source, workspace } => {
            let (path, base, ext) = source_location(&source)?;
            let (split, scaled) = paths(&path, &base, &ext, &workspace)?;
            cleanup_workspace(&split, &scaled)?;
            Ok(json!({}))
        }
        AnimationFlow::Finish {
            source,
            workspace,
            interrupted,
            scaled,
            delete_original,
            replace_original,
            trash_original,
            trash_replaced,
            output_directory,
            keep_name,
            keep_parent,
            overwrite,
            result,
        } => {
            let (path, base, ext) = source_location(&source)?;
            let (split, scaled_dir) = paths(&path, &base, &ext, &workspace)?;
            cleanup_workspace(&split, &scaled_dir)?;
            if interrupted {
                return Ok(json!({"status":"Interrupted", "progress":false}));
            }
            if !scaled {
                return Ok(json!({"status":"Failed", "progress":true}));
            }
            match fs::metadata(&path) {
                Ok(metadata) if metadata.is_file() => {}
                Ok(_) => return Err("animation source is not a file".into()),
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
                    return Err("animation source is not a file".into());
                }
                Err(error) => return Err(format!("unable to inspect animation source: {error}")),
            }
            let output = Path::new(&result);
            if !output.is_file() {
                return Ok(
                    json!({"status":"Failed", "progress":true, "message":"Unable to assemble APNG."}),
                );
            }
            if fs::canonicalize(output).map_err(|e| e.to_string())?
                == fs::canonicalize(&path).map_err(|e| e.to_string())?
            {
                return Err("animation output is the original".into());
            }
            if replace_original || delete_original {
                crate::files::file_delete::validate(&path, output)
                    .map_err(|error| format!("invalid animation output: {error}"))?;
            }
            let mut final_path = result.clone();
            let mut recovery = None;
            if replace_original {
                recovery = Some(replace(&path, output, trash_replaced)?);
                final_path = path.to_string_lossy().into_owned();
            } else if delete_original {
                if trash_original {
                    trash(&path)?;
                } else {
                    fs::remove_file(&path).map_err(|e| format!("remove original: {e}"))?;
                }
            }
            if let Some(directory) = output_directory {
                final_path = file_movement::execute(Movement::Output {
                    output: final_path,
                    source: source.clone(),
                    directory,
                    keep_name,
                    keep_parent,
                    overwrite,
                })
                .map_err(|e| match &recovery {
                    Some(path) => format!(
                        "move animation output: {e}; recovery retained at {}",
                        path.display()
                    ),
                    None => format!("move animation output: {e}"),
                })?["path"]
                    .as_str()
                    .ok_or("output path unavailable")?
                    .to_owned();
            }
            Ok(
                json!({"status": if replace_original || delete_original { "Finished, original file deleted" } else { "Finished" }, "progress":true, "output": final_path, "recovery": recovery}),
            )
        }
    }
}
