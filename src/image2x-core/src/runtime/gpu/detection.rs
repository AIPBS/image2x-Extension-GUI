//! Standalone engine GPU detection using the existing supervised probe.

use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::ipc::cancel::frames::Cancellation;

static NEXT: AtomicU64 = AtomicU64::new(0);

fn text(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "GPU probe path is not UTF-8".into())
}

fn fixture() -> Result<PathBuf, String> {
    let parent = std::env::temp_dir();
    for _ in 0..128 {
        let directory = parent.join(format!(
            "image2x-gpu-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        match fs::create_dir(&directory) {
            Ok(()) => return Ok(directory),
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("cannot reserve GPU probe directory: {error}")),
        }
    }
    Err("cannot reserve GPU probe directory".into())
}

fn arguments(
    engine: &str,
    application: &Path,
    directory: &Path,
    id: u32,
) -> Result<Vec<String>, String> {
    let pair = |model: &str, tile: bool| -> Result<Vec<String>, String> {
        let mut args = vec![
            "-0".into(),
            text(&directory.join("Compatibility_Test.png"))?,
            "-1".into(),
            text(&directory.join("Compatibility_Test_1.png"))?,
            "-o".into(),
            text(&directory.join("result.png"))?,
            "-g".into(),
            id.to_string(),
            "-j".into(),
            "1:1:1".into(),
            "-m".into(),
            model.into(),
        ];
        if tile {
            args.extend(["-t".into(), "128".into()]);
        }
        Ok(args)
    };
    match engine {
        "rife-ncnn-vulkan" => return pair("rife-v2.4", false),
        "cain-ncnn-vulkan" => return pair("cain", false),
        "dain-ncnn-vulkan" => return pair("best", true),
        "ifrnet-ncnn-vulkan" => return pair("IFRNet_Vimeo90K", false),
        _ => {}
    }
    let (model, scale, denoise, jobs) = match engine {
        "waifu2x-ncnn-vulkan" => ("models-upconv_7_anime_style_art_rgb", "2", Some("0"), true),
        "srmd-ncnn-vulkan" => ("models-srmd", "2", Some("0"), true),
        "realsr-ncnn-vulkan" => ("models-DF2K_JPEG", "4", None, false),
        "realesrgan-ncnn-vulkan" => ("models", "4", Some("realesrgan-x4plus"), false),
        "realcugan-ncnn-vulkan" => ("models-se", "2", Some("-1"), false),
        _ => return Err(format!("unsupported GPU detection engine: {engine}")),
    };
    let mut args = vec![
        "-i".into(),
        text(&directory.join("Compatibility_Test.png"))?,
        "-o".into(),
        text(&directory.join("result.png"))?,
        "-s".into(),
        scale.into(),
    ];
    if let Some(denoise) = denoise {
        args.extend(["-n".into(), denoise.into()]);
    }
    args.extend([
        "-t".into(),
        "32".into(),
        "-m".into(),
        text(
            &crate::runtime::runtime_root(application)
                .join(engine)
                .join(model),
        )?,
    ]);
    if jobs {
        args.extend(["-j".into(), "1:1:1".into()]);
    }
    args.extend(["-g".into(), id.to_string()]);
    Ok(args)
}

/// The cancellation registration and private fixture outlive all probe children.
pub(crate) fn run(application: &Path, request_id: &str, engine: &str) -> Result<Value, String> {
    if engine == "waifu2x-converter" {
        return converter_processors(application, request_id);
    }
    if engine == "anime4k" {
        let cancel = Cancellation::register(request_id)?;
        let runtime = crate::runtime::runtime_records(application)
            .into_iter()
            .find(|record| record.engine == "anime4k" && record.available)
            .ok_or("Anime4K runtime is unavailable")?;
        let deadline = Instant::now() + Duration::from_secs(60);
        let result = crate::engines::frame::pass::process::run(
            &runtime.executable,
            &["-l".into()],
            &runtime.directory,
            deadline,
            &cancel,
        );
        if result.started && !result.finished {
            return Err(format!(
                "Anime4K device listing cleanup unconfirmed: {}",
                result.diagnostic
            ));
        }
        if !result.started || result.exit_code != Some(0) || !result.diagnostic.is_empty() {
            return Err(format!(
                "Anime4K device listing failed: {} {}",
                result.diagnostic, result.stderr
            ));
        }
        if cancel.is_cancelled() {
            return Err("Anime4K device listing cancelled".into());
        }
        return Ok(json!({"listing": result.stdout, "diagnostic": result.stderr}));
    }
    let mut cancel = Cancellation::register(request_id)?;
    let directory = fixture()?;
    let mut retain = false;
    let outcome = (|| -> Result<Value, String> {
        let pair = matches!(
            engine,
            "rife-ncnn-vulkan" | "cain-ncnn-vulkan" | "dain-ncnn-vulkan" | "ifrnet-ncnn-vulkan"
        );
        crate::compat::plan::prepare(&directory).map_err(|e| format!("GPU probe fixture: {e}"))?;
        let runtime = crate::runtime::runtime_root(application).join(engine);
        let executable = runtime.join(engine);
        let program = text(&executable)?;
        let output = directory.join("result.png");
        let mut ids = Vec::new();
        let mut id = 0u32;
        loop {
            if cancel.is_cancelled() {
                return Err("GPU detection cancelled".into());
            }
            let args = arguments(engine, application, &directory, id)?;
            let result = crate::compat::engine_probe::run_engine_test_cancellable(
                &program,
                &args,
                &runtime,
                60_000,
                &output,
                "hardware_gpu",
                &cancel,
            );
            if result.started && !result.finished {
                retain = true;
                return Err(format!(
                    "GPU probe cleanup unconfirmed; fixtures retained at {}",
                    directory.display()
                ));
            }
            if cancel.is_cancelled() {
                return Err("GPU detection cancelled".into());
            }
            if !result.started || result.exit_code.is_none() {
                return Err(format!(
                    "GPU probe could not complete: {}",
                    result.diagnostic
                ));
            }
            if !result.passed {
                // Earlier devices already passed; the scan ends at the first one
                // that does not. A scan that finds no device is a failed detection.
                if !ids.is_empty() {
                    return Ok(json!({"ids": ids}));
                }
                return Err(if result.diagnostic.is_empty() {
                    "GPU probe did not produce a hardware result".to_owned()
                } else {
                    result.diagnostic
                });
            }
            if pair {
                crate::compat::engine_probe::decode_png(&output)
                    .map_err(|error| format!("invalid GPU probe image: {error}"))?;
            }
            ids.push(i32::try_from(id).map_err(|_| "GPU ID overflow")?);
            id = id.checked_add(1).ok_or("GPU ID overflow")?;
        }
    })();
    let cancelled = cancel.complete();
    let cleanup = if retain {
        Ok(())
    } else {
        fs::remove_dir_all(&directory).map_err(|e| format!("GPU probe cleanup: {e}"))
    };
    if cancelled {
        return Err("GPU detection cancelled".into());
    }
    match (outcome, cleanup) {
        (Err(error), Err(cleanup)) => Err(format!("{error}; {cleanup}")),
        (Err(error), _) | (_, Err(error)) => Err(error),
        (Ok(value), Ok(())) => Ok(value),
    }
}

fn converter_processors(application: &Path, id: &str) -> Result<Value, String> {
    let cancel = Cancellation::register(id)?;
    let runtime = crate::runtime::runtime_records(application)
        .into_iter()
        .find(|record| record.engine == "waifu2x-converter" && record.available)
        .ok_or("Waifu2x Converter runtime is unavailable")?;
    let directory = fixture()?;
    let mut retain = false;
    let outcome = (|| {
        crate::compat::plan::prepare(&directory).map_err(|e| format!("processor fixture: {e}"))?;
        let deadline = Instant::now() + Duration::from_secs(60);
        let list = crate::engines::frame::pass::process::run(
            &runtime.executable,
            &["-l".into()],
            &runtime.directory,
            deadline,
            &cancel,
        );
        if list.started && !list.finished {
            retain = true;
            return Err(format!(
                "processor list cleanup unconfirmed: {}",
                list.diagnostic
            ));
        }
        if !list.started || list.exit_code != Some(0) || !list.diagnostic.is_empty() {
            return Err(format!(
                "processor list failed: {} {}",
                list.diagnostic, list.stderr
            ));
        }
        let mut ids = Vec::new();
        for line in list.stdout.lines() {
            if cancel.is_cancelled() {
                return Err("processor detection cancelled".into());
            }
            let Some((prefix, _)) = line.split_once(':') else {
                continue;
            };
            let Ok(processor) = prefix.trim().parse::<u32>() else {
                continue;
            };
            let settings = crate::engines::still::converter::Settings {
                processor: Some(processor),
                block_size: 0,
                disable_gpu: false,
                force_opencl: false,
                tta: false,
            };
            let input = text(&directory.join("Compatibility_Test.png"))?;
            let output = directory.join("converter-result.png");
            let stage = crate::engines::still::converter::plan(
                &input,
                &text(&output)?,
                2,
                1,
                &runtime.directory,
                &settings,
            )?;
            let deadline = Instant::now() + Duration::from_secs(60);
            let result = crate::engines::frame::pass::process::run(
                &runtime.executable,
                &stage.args,
                &runtime.directory,
                deadline,
                &cancel,
            );
            if result.started && !result.finished {
                retain = true;
                return Err(format!(
                    "processor test cleanup unconfirmed: {}",
                    result.diagnostic
                ));
            }
            if cancel.is_cancelled() {
                return Err("processor detection cancelled".into());
            }
            if !result.started || result.exit_code.is_none() {
                return Err(format!("processor test failed: {}", result.diagnostic));
            }
            if result.exit_code == Some(0)
                && result.diagnostic.is_empty()
                && crate::compat::engine_probe::decode_png(&output).is_ok()
            {
                ids.push(processor);
            }
            match fs::remove_file(&output) {
                Ok(()) => {}
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
                Err(error) => return Err(format!("processor output cleanup: {error}")),
            }
        }
        Ok(json!({"ids": ids, "listing": list.stdout}))
    })();
    if retain {
        return Err(format!(
            "{}; processor workspace retained at {}",
            outcome
                .err()
                .unwrap_or_else(|| "cleanup unconfirmed".into()),
            directory.display()
        ));
    }
    let cleanup =
        fs::remove_dir_all(&directory).map_err(|e| format!("processor fixture cleanup: {e}"));
    match (outcome, cleanup) {
        (Err(a), Err(b)) => Err(format!("{a}; {b}")),
        (Err(a), _) | (_, Err(a)) => Err(a),
        (Ok(value), Ok(())) => Ok(value),
    }
}
