//! Concurrent Caffe frame workers, one supervised child per selected device.
use std::ffi::OsString;
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::animation::engine::{CaffeDevice, CaffeSettings};
use crate::runtime::process::ProcessResult;

fn text(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "Caffe frame path is not UTF-8".into())
}

pub(crate) fn validate_models(model: &Path, denoise: i32) -> Result<(), String> {
    let info_path = model.join("info.json");
    let data = std::fs::read(&info_path)
        .map_err(|error| format!("Caffe model metadata {}: {error}", info_path.display()))?;
    let info: serde_json::Value = serde_json::from_slice(&data).map_err(|error| {
        format!(
            "invalid Caffe model metadata {}: {error}",
            info_path.display()
        )
    })?;
    let mut names = vec!["scale2.0x_model".to_owned()];
    if denoise >= 0 {
        let combined = info["has_noise_scale"].as_bool().unwrap_or(false);
        names.push(if combined {
            format!("noise{denoise}_scale2.0x_model")
        } else {
            format!("noise{denoise}_model")
        });
    }
    for name in names {
        let exists = |suffix: &str| {
            std::fs::metadata(model.join(format!("{name}{suffix}")))
                .is_ok_and(|metadata| metadata.is_file() && metadata.len() > 0)
        };
        if !(exists(".prototxt") && exists(".json")
            || exists(".json.caffemodel") && (exists(".prototxt") || exists(".prototxt.protobin")))
        {
            return Err(format!(
                "Caffe selected model files are unavailable: {}/{}",
                model.display(),
                name
            ));
        }
    }
    Ok(())
}

pub(crate) struct RunRequest<'a> {
    pub executable: &'a Path,
    pub runtime: &'a Path,
    pub source: &'a Path,
    pub output: &'a Path,
    pub names: &'a [OsString],
    pub model: &'a Path,
    pub scale: u32,
    pub denoise: i32,
    pub tta: bool,
    pub settings: &'a CaffeSettings,
    pub threads: Option<&'a str>,
    pub deadline: Instant,
    pub cancel: &'a Cancellation,
}

pub(crate) fn run(request: RunRequest<'_>) -> Result<ProcessResult, String> {
    let RunRequest {
        executable,
        runtime,
        source,
        output,
        names,
        model,
        scale,
        denoise,
        tta,
        settings,
        threads,
        deadline,
        cancel,
    } = request;
    if !matches!(settings.process.as_str(), "cpu" | "gpu" | "cudnn")
        || !(-1..=3).contains(&denoise)
        || (settings.process == "cpu" && !settings.devices.is_empty())
    {
        return Err("invalid Caffe settings".into());
    }
    validate_models(model, denoise)?;
    let devices = if settings.devices.is_empty() {
        vec![CaffeDevice {
            gpu: settings.gpu,
            batch: settings.batch,
            crop: settings.crop,
        }]
    } else {
        settings.devices.clone()
    };
    if devices.iter().any(|device| {
        device.batch == 0
            || device.batch > i32::MAX as u32
            || device.crop == 0
            || device.crop > i32::MAX as u32
            || device.gpu > i32::MAX as u32
    }) {
        return Err("invalid Caffe GPU batch or crop size".into());
    }
    let model = text(model)?;
    let mut jobs = Vec::with_capacity(names.len());
    for name in names {
        jobs.push((text(&source.join(name))?, text(&output.join(name))?));
    }
    let failed = AtomicBool::new(false);
    let worker_count = devices.len();
    let limit = crate::media::animation::engine::parallel_limit(threads, worker_count)?;
    std::thread::scope(|scope| -> Result<ProcessResult, String> {
        let mut result = None;
        for (group_index, group) in devices.chunks(limit).enumerate() {
            if failed.load(Ordering::Acquire) || cancel.is_cancelled() {
                break;
            }
            let mut workers = Vec::new();
            for (offset, device) in group.iter().enumerate() {
                let index = group_index * limit + offset;
                if index >= jobs.len() {
                    break;
                }
                let jobs = &jobs;
                let failed = &failed;
                let model = &model;
                let worker = std::thread::Builder::new()
                    .spawn_scoped(scope, move || {
                        let mut last = crate::engines::frame::pass::process::failure(
                            "Caffe worker has no frames",
                        );
                        for (input, output) in jobs.iter().skip(index).step_by(worker_count) {
                            if failed.load(Ordering::Acquire) || cancel.is_cancelled() {
                                break;
                            }
                            let mut args = vec![
                                "-i".into(),
                                input.clone(),
                                "-o".into(),
                                output.clone(),
                                "-s".into(),
                                scale.to_string(),
                                "-m".into(),
                                if denoise < 0 {
                                    "scale".into()
                                } else {
                                    "noise_scale".into()
                                },
                                "-n".into(),
                                denoise.max(0).to_string(),
                                "-p".into(),
                                settings.process.clone(),
                                "--model_dir".into(),
                                model.clone(),
                                "-t".into(),
                                if tta { "1".into() } else { "0".into() },
                                "-b".into(),
                                device.batch.to_string(),
                                "-c".into(),
                                device.crop.to_string(),
                            ];
                            if settings.process != "cpu" {
                                args.extend(["--gpu".into(), device.gpu.to_string()]);
                            }
                            last = crate::engines::frame::pass::process::run(
                                executable, &args, runtime, deadline, cancel,
                            );
                            if !last.started
                                || !last.finished
                                || last.exit_code != Some(0)
                                || !last.diagnostic.is_empty()
                                || cancel.is_cancelled()
                            {
                                failed.store(true, Ordering::Release);
                                break;
                            }
                        }
                        last
                    })
                    .map_err(|error| format!("cannot start Caffe frame worker: {error}"))?;
                workers.push(worker);
            }
            for worker in workers {
                let next = worker
                    .join()
                    .map_err(|_| "Caffe worker panicked; process cleanup unconfirmed")?;
                let bad = !next.started
                    || !next.finished
                    || next.exit_code != Some(0)
                    || !next.diagnostic.is_empty();
                if next.started && !next.finished {
                    return Err("Caffe process cleanup unconfirmed".into());
                }
                let prior_bad = result.as_ref().is_some_and(|value: &ProcessResult| {
                    !value.started
                        || !value.finished
                        || value.exit_code != Some(0)
                        || !value.diagnostic.is_empty()
                });
                let prior_unstarted = result
                    .as_ref()
                    .is_some_and(|value: &ProcessResult| !value.started);
                if result.is_none() || (bad && (!prior_bad || (prior_unstarted && next.started))) {
                    result = Some(next);
                }
            }
        }
        match result {
            Some(result) => Ok(result),
            None if cancel.is_cancelled() => Ok(crate::engines::frame::pass::process::failure(
                "Caffe processing cancelled",
            )),
            None => Err("Caffe has no frames".into()),
        }
    })
}
