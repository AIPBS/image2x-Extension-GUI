//! Waifu2x still-image policy using the existing image and resolution services.
use crate::image::image_media_request::ImageMediaRequest;
use crate::ipc::frame_cancel::Cancellation;
use serde::Deserialize;
use serde_json::{json, Value};
use std::path::Path;

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum Request {
    Run {
        #[serde(flatten)]
        job: crate::engines::waifu2x_job::Job,
    },
    CompletionPlan {
        original: String,
        output: String,
        delete_original: bool,
        replace_original: bool,
        trash_delete: bool,
        trash_replace: bool,
        move_output: bool,
    },
    Prepare {
        original: String,
        directory: String,
        preprocess: bool,
        alpha: bool,
        scale: f64,
        custom: Option<[i32; 2]>,
        denoise: i32,
    },
    Finish {
        original: String,
        input: String,
        source: String,
        directory: String,
        scale: i32,
        engine_scale: i32,
        custom: Option<[i32; 2]>,
        aspect: String,
        output: String,
        format: String,
        quality: u32,
        auto_alpha: bool,
        check_alpha: bool,
        scale_label: String,
        denoise: i32,
        #[serde(default)]
        source_has_alpha: Option<bool>,
    },
}

fn media(
    cancel: &Cancellation,
    request: ImageMediaRequest,
    application: &Path,
) -> Result<Value, String> {
    crate::image::image_media::run_in_scope(request, application, cancel)
}

fn field<'a>(value: &'a Value, name: &str) -> Result<&'a str, String> {
    value
        .get(name)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("image service omitted {name}"))
}

pub fn run(id: &str, request: Request, application: &Path) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    match request {
        Request::Run { job } => crate::engines::waifu2x_job::run(id, job, application, &cancel),
        other => run_in_scope(other, application, &cancel),
    }
}

pub(crate) fn run_in_scope(
    request: Request,
    application: &Path,
    cancel: &Cancellation,
) -> Result<Value, String> {
    run_real_in_scope(request, application, cancel, false)
}

pub(crate) fn run_real_in_scope(
    request: Request,
    application: &Path,
    cancel: &Cancellation,
    omit_denoise: bool,
) -> Result<Value, String> {
    match request {
        Request::Run { .. } => Err("nested waifu2x job is invalid".into()),
        Request::CompletionPlan {
            original,
            output,
            delete_original,
            replace_original,
            trash_delete,
            trash_replace,
            move_output,
        } => {
            if original.is_empty() || output.is_empty() {
                return Err("missing image completion paths".into());
            }
            let operation = if replace_original {
                Some(
                    json!({"type": "file_movement", "action": "replace_original",
                    "original": original, "output": output, "trash": trash_replace}),
                )
            } else if delete_original {
                Some(json!({"type": "file_operation",
                    "operation": if trash_delete { "trash_original" } else { "remove_file" },
                    "path": original, "output": output}))
            } else {
                None
            };
            Ok(
                json!({"operation": operation, "stop_on_failure": replace_original,
                "move_output": move_output}),
            )
        }
        Request::Prepare {
            original,
            directory,
            preprocess,
            alpha,
            scale,
            custom,
            denoise,
        } => {
            let prepared = media(
                cancel,
                ImageMediaRequest::Preprocess {
                    input_path: original.clone(),
                    directory: Some(directory),
                    alpha,
                    enabled: preprocess,
                },
                application,
            )?;
            let source = field(&prepared, "output_path")?.to_owned();
            let (height, width, ratio, custom_enabled) = if custom.is_some() || scale.fract() != 0.0
            {
                let info = media(
                    cancel,
                    ImageMediaRequest::Inspect {
                        input_path: source.clone(),
                    },
                    application,
                )?;
                let h = info["height"]
                    .as_i64()
                    .and_then(|v| i32::try_from(v).ok())
                    .ok_or("invalid image height")?;
                let w = info["width"]
                    .as_i64()
                    .and_then(|v| i32::try_from(v).ok())
                    .ok_or("invalid image width")?;
                let dims = custom.map(|[w, h]| (h, w));
                let (height, width, ratio) = crate::image::resolution::scale_resolution(
                    h,
                    w,
                    dims,
                    if dims.is_none() { Some(scale) } else { None },
                    false,
                )?;
                (height, width, ratio, true)
            } else {
                if !scale.is_finite() || scale < 1.0 || scale > i32::MAX as f64 {
                    return Err("invalid image scale".into());
                }
                (0, 0, scale as i32, false)
            };
            let names = crate::files::file_naming::image_names(
                &source,
                &original,
                ratio,
                if omit_denoise { None } else { Some(denoise) },
                if custom_enabled {
                    Some((width, height))
                } else {
                    None
                },
            )
            .map_err(|e| e.to_string())?;
            Ok(
                json!({"source": source, "scale": ratio, "custom": custom_enabled,
                "width": width, "height": height, "names": names}),
            )
        }
        Request::Finish {
            original,
            input,
            source,
            directory,
            scale,
            engine_scale,
            custom,
            aspect,
            output,
            mut format,
            quality,
            auto_alpha,
            check_alpha,
            scale_label,
            denoise,
            source_has_alpha,
        } => {
            let mut input = input;
            if engine_scale != scale || custom.is_some() {
                let [width, height] = match custom {
                    Some(size) => size,
                    None => {
                        let info = media(
                            cancel,
                            ImageMediaRequest::Inspect { input_path: source },
                            application,
                        )?;
                        let w = info["width"]
                            .as_u64()
                            .and_then(|n| u32::try_from(n).ok())
                            .ok_or("invalid image width")?;
                        let h = info["height"]
                            .as_u64()
                            .and_then(|n| u32::try_from(n).ok())
                            .ok_or("invalid image height")?;
                        let factor = u32::try_from(scale).map_err(|_| "invalid image scale")?;
                        [
                            i32::try_from(w.checked_mul(factor).ok_or("image width overflow")?)
                                .map_err(|_| "image width overflow")?,
                            i32::try_from(h.checked_mul(factor).ok_or("image height overflow")?)
                                .map_err(|_| "image height overflow")?,
                        ]
                    }
                };
                let resized = Path::new(&directory)
                    .join("resized.png")
                    .to_str()
                    .ok_or("invalid staging path")?
                    .to_owned();
                media(
                    cancel,
                    ImageMediaRequest::Resize {
                        input_path: input,
                        output_path: resized.clone(),
                        width: u32::try_from(width).map_err(|_| "invalid resize width")?,
                        height: u32::try_from(height).map_err(|_| "invalid resize height")?,
                        aspect,
                    },
                    application,
                )?;
                input = resized;
            }
            let format_alpha_known =
                source_has_alpha.is_some() && auto_alpha && (format == "jpg" || format == "tga");
            if format_alpha_known && source_has_alpha == Some(true) {
                format = "png".into();
            }
            let prepared = media(
                cancel,
                ImageMediaRequest::PrepareOutput {
                    original_path: original.clone(),
                    input_path: input,
                    output_path: output,
                    format,
                    quality,
                    auto_alpha: auto_alpha && !format_alpha_known,
                    scale_label,
                    denoise: if omit_denoise { None } else { Some(denoise) },
                },
                application,
            )?;
            let input = field(&prepared, "input_path")?.to_owned();
            let output = field(&prepared, "output_path")?.to_owned();
            if check_alpha && auto_alpha {
                let alpha = media(
                    cancel,
                    ImageMediaRequest::CheckAlphaLoss {
                        original_path: original.clone(),
                        output_path: input.clone(),
                    },
                    application,
                )?;
                if alpha["alpha_lost"]
                    .as_bool()
                    .ok_or("invalid alpha inspection result")?
                {
                    return Ok(json!({"retry_alpha": true}));
                }
            }
            media(
                cancel,
                ImageMediaRequest::Publish {
                    input_path: input,
                    output_path: output.clone(),
                    original_path: original,
                },
                application,
            )?;
            Ok(json!({"retry_alpha": false, "output_path": output}))
        }
    }
}
