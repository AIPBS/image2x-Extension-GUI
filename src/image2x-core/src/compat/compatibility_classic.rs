//! Supervised compatibility checks for the official non-Vulkan CLIs.
use crate::ipc::frame_cancel::Cancellation;
use serde_json::{json, Value};
use std::path::Path;
use std::time::{Duration, Instant};

fn process(
    program: &Path,
    cwd: &Path,
    args: &[String],
    cancel: &Cancellation,
) -> Result<crate::runtime::process::ProcessResult, String> {
    let result = crate::engines::frame_process::run(
        program,
        args,
        cwd,
        Instant::now() + Duration::from_secs(60),
        cancel,
    );
    if result.started && !result.finished {
        return Err(format!(
            "compatibility process cleanup unconfirmed: {}",
            result.diagnostic
        ));
    }
    if cancel.is_cancelled() {
        return Err("Compatibility suite cancelled.".into());
    }
    Ok(result)
}

fn image(
    program: &Path,
    cwd: &Path,
    args: &[String],
    output: &Path,
    cancel: &Cancellation,
) -> Result<Option<bool>, String> {
    match std::fs::remove_file(output) {
        Ok(()) => {}
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
        Err(error) => return Err(format!("compatibility output cleanup: {error}")),
    }
    let result = process(program, cwd, args, cancel)?;
    if !result.started {
        return Ok(None);
    }
    let valid = crate::compat::engine_probe::decode_png(output).is_ok()
        && std::fs::File::open(output)
            .ok()
            .and_then(|file| png::Decoder::new(file).read_info().ok())
            .is_some_and(|reader| reader.info().width == 64 && reader.info().height == 64);
    Ok(Some(
        result.exit_code == Some(0) && result.diagnostic.is_empty() && valid,
    ))
}

fn state(value: Option<bool>) -> &'static str {
    match value {
        Some(true) => "pass",
        Some(false) => "fail",
        None => "not_tested",
    }
}

pub(crate) fn run(
    application: &Path,
    directory: &Path,
    cancel: &Cancellation,
) -> Result<Vec<Value>, String> {
    let input = directory
        .join("Compatibility_Test.png")
        .to_string_lossy()
        .into_owned();
    let output = directory.join("classic-result.png");
    let out = output.to_string_lossy().into_owned();
    let records = crate::runtime::runtime_records(application);
    let mut events = Vec::new();
    for engine in ["waifu2x-converter", "anime4k"] {
        let Some(runtime) = records.iter().find(|r| r.engine == engine && r.available) else {
            events.push(
                json!({"kind":"classic", "key":engine, "cpu_state":"not_tested",
                "gpu_state":"not_tested", "diagnostic":"Runtime or models are unavailable."}),
            );
            continue;
        };
        let list = process(
            &runtime.executable,
            &runtime.directory,
            &["-l".into()],
            cancel,
        )?;
        let listed = list.started && list.exit_code == Some(0) && list.diagnostic.is_empty();
        let mut cpu = None;
        let mut gpu = None;
        if engine == "anime4k" {
            let args = vec![
                "-i".into(),
                input.clone(),
                "-o".into(),
                out.clone(),
                "-z".into(),
                "2".into(),
            ];
            cpu = image(
                &runtime.executable,
                &runtime.directory,
                &args,
                &output,
                cancel,
            )?;
            let mut platform = None;
            let mut devices = Vec::new();
            if listed {
                for line in list.stdout.lines() {
                    let line = line.trim();
                    if let Some(value) = line.strip_prefix("Platform ") {
                        platform = value
                            .split_once(':')
                            .and_then(|(id, _)| id.trim().parse::<u32>().ok());
                    } else if let Some(value) = line.strip_prefix("Device ") {
                        if let (Some(platform), Some(device)) = (
                            platform,
                            value
                                .split_once(':')
                                .and_then(|(id, _)| id.trim().parse::<u32>().ok()),
                        ) {
                            devices.push((platform, device));
                        }
                    }
                }
            }
            for (platform, device) in devices {
                let mut gpu_args = args.clone();
                gpu_args.extend([
                    "-q".into(),
                    "-h".into(),
                    platform.to_string(),
                    "-d".into(),
                    device.to_string(),
                ]);
                if let Some(passed) = image(
                    &runtime.executable,
                    &runtime.directory,
                    &gpu_args,
                    &output,
                    cancel,
                )? {
                    gpu = Some(gpu.unwrap_or(false) || passed);
                    if passed {
                        break;
                    }
                }
            }
        } else {
            let base = vec![
                "-i".into(),
                input.clone(),
                "-o".into(),
                out.clone(),
                "--scale-ratio".into(),
                "2".into(),
                "--noise-level".into(),
                "1".into(),
                "--model-dir".into(),
                runtime
                    .directory
                    .join("models_rgb")
                    .to_string_lossy()
                    .into_owned(),
            ];
            let mut cpu_args = base.clone();
            cpu_args.push("--disable-gpu".into());
            cpu = image(
                &runtime.executable,
                &runtime.directory,
                &cpu_args,
                &output,
                cancel,
            )?;
            let processors: Vec<_> = list
                .stdout
                .lines()
                .filter_map(|line| {
                    if !listed {
                        return None;
                    }
                    let kind = line
                        .rsplit_once('(')?
                        .1
                        .split_once(')')?
                        .0
                        .to_ascii_uppercase();
                    if !kind.contains("GPU") && !kind.contains("CUDA") {
                        return None;
                    }
                    line.split_once(':')?.0.trim().parse::<u32>().ok()
                })
                .collect();
            for id in processors {
                let mut args = base.clone();
                args.extend(["-p".into(), id.to_string()]);
                if let Some(passed) = image(
                    &runtime.executable,
                    &runtime.directory,
                    &args,
                    &output,
                    cancel,
                )? {
                    gpu = Some(gpu.unwrap_or(false) || passed);
                    if passed {
                        break;
                    }
                }
            }
        }
        events.push(json!({"kind":"classic", "key":engine, "cpu_state":state(cpu),
            "gpu_state":state(gpu), "diagnostic":if listed { "" } else { "Device listing could not be completed." }}));
    }
    Ok(events)
}
