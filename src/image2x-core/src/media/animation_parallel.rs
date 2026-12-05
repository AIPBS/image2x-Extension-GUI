//! Parallel device batches inside an owned animation workspace.
use crate::ipc::frame_cancel::Cancellation;
use crate::media::animation_engine::{self, Device, EngineRequest, EngineResult};
use std::fs::{self, OpenOptions};
use std::path::Path;
use std::sync::atomic::Ordering;
use std::time::Instant;

pub(crate) fn run(
    application: &Path,
    request: &EngineRequest,
    deadline: Instant,
    cancel: &Cancellation,
    progress: &mut dyn FnMut(usize, usize, u64, &Path, &Path, bool) -> Result<(), String>,
) -> Result<EngineResult, String> {
    let engine = match request.engine.as_str() {
        "anime4k" => "anime4k",
        "waifu2x-converter" => "waifu2x-converter",
        _ => return Err("unsupported parallel animation engine".into()),
    };
    let root =
        fs::canonicalize(&request.workspace).map_err(|e| format!("animation workspace: {e}"))?;
    let input = fs::canonicalize(&request.input).map_err(|e| format!("animation frames: {e}"))?;
    if input == root || !input.starts_with(&root) {
        return Err("animation frames must be inside their workspace".into());
    }
    let mut entries = fs::read_dir(&input)
        .map_err(|e| format!("animation frames: {e}"))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("animation frames: {e}"))?;
    entries.sort_by_key(|entry| entry.file_name());
    if entries.is_empty() || entries.len() != request.expected_frames {
        return Err("animation frame count does not match metadata".into());
    }
    for entry in &entries {
        if !entry
            .file_type()
            .map_err(|e| format!("animation frame: {e}"))?
            .is_file()
            || entry
                .path()
                .extension()
                .and_then(|s| s.to_str())
                .is_none_or(|s| !s.eq_ignore_ascii_case("png"))
        {
            return Err("animation frame is not a regular PNG".into());
        }
    }
    let lease = crate::engines::waifu2x_retry::Lease::register_for(&request.id, engine)?;
    let mut generation = lease.generation.load(Ordering::Acquire);
    let mut attempt = 0u64;
    loop {
        if cancel.is_cancelled() || Instant::now() >= deadline {
            return Err("animation processing cancelled or timed out".into());
        }
        attempt += 1;
        let work = root.join(format!("parallel-{attempt}"));
        fs::create_dir(&work).map_err(|e| format!("reserve animation batches: {e}"))?;
        let merged = work.join("merged");
        fs::create_dir(&merged).map_err(|e| format!("reserve animation output: {e}"))?;
        let count = request.converter_devices.len().min(entries.len());
        let mut batches = Vec::new();
        for (index, device) in request.converter_devices.iter().take(count).enumerate() {
            let dir = work.join(format!("batch-{index}"));
            fs::create_dir(&dir).map_err(|e| format!("reserve animation batch: {e}"))?;
            let frames = dir.join("frames");
            fs::create_dir(&frames).map_err(|e| format!("reserve animation frames: {e}"))?;
            let mut names = Vec::new();
            for entry in entries.iter().skip(index).step_by(count) {
                if cancel.is_cancelled() {
                    return Err("animation processing cancelled".into());
                }
                let mut source =
                    fs::File::open(entry.path()).map_err(|e| format!("animation frame: {e}"))?;
                let mut target = OpenOptions::new()
                    .write(true)
                    .create_new(true)
                    .open(frames.join(entry.file_name()))
                    .map_err(|e| format!("reserve animation frame: {e}"))?;
                std::io::copy(&mut source, &mut target)
                    .map_err(|e| format!("copy animation frame: {e}"))?;
                names.push(entry.file_name());
            }
            let batch = EngineRequest {
                id: format!("{}-device-{index}", request.id),
                engine: request.engine.clone(),
                input: frames,
                workspace: dir,
                expected_frames: names.len(),
                scale: request.scale,
                denoise: request.denoise,
                model: request.model.clone(),
                tta: request.tta,
                always_use_2x: request.always_use_2x,
                threads: request.threads.clone(),
                retry_count: request.retry_count,
                force_retry_count: request.force_retry_count,
                converter: request.converter.clone(),
                converter_devices: Vec::new(),
                anime: request.anime.clone(),
                caffe: None,
            };
            batches.push((batch, device.clone(), names));
        }
        progress(0, 1, attempt, &input, &work, false)?;
        let interrupted = cancel.interruptible(lease.generation.clone(), generation);
        let limit = animation_engine::parallel_limit(request.threads.as_deref(), batches.len())?;
        let results = std::thread::scope(|scope| {
            let mut results = Vec::new();
            let mut errors = Vec::new();
            for group in batches.chunks(limit) {
                if interrupted.is_cancelled() {
                    break;
                }
                let workers: Vec<_> = group
                    .iter()
                    .map(|(batch, device, _)| {
                        let interrupted = &interrupted;
                        scope.spawn(move || {
                            animation_engine::run_with_retry_policy(
                                application,
                                batch,
                                deadline,
                                interrupted,
                                &mut |_| {
                                    Ok(Device {
                                        gpu: Some(device.id.clone()),
                                        tile: Some(device.tile.to_string()),
                                    })
                                },
                                &mut |_, _, _, _, _, _| Ok(()),
                                false,
                            )
                        })
                    })
                    .collect();
                for worker in workers {
                    match worker.join() {
                        Ok(Ok(result)) => results.push(result),
                        Ok(Err(error)) => errors.push(error),
                        Err(_) => {
                            errors.push("animation worker failed; cleanup unconfirmed".into())
                        }
                    }
                }
                if !errors.is_empty() {
                    break;
                }
            }
            if cancel.is_cancelled() {
                errors.push("animation processing cancelled".into());
            }
            if errors.is_empty() {
                Ok(results)
            } else {
                Err(errors.join("; "))
            }
        });
        let next = lease.generation.load(Ordering::Acquire);
        if let Err(error) = &results {
            if error.contains("cleanup unconfirmed") {
                return Err(error.clone());
            }
            if next == generation || cancel.is_cancelled() {
                return Err(error.clone());
            }
        }
        if next != generation {
            fs::remove_dir_all(&work).map_err(|e| format!("animation retry cleanup: {e}"))?;
            generation = next;
            continue;
        }
        'collect: for ((_, _, names), result) in batches.into_iter().zip(results?) {
            for name in names {
                if cancel.is_cancelled() {
                    return Err("animation processing cancelled".into());
                }
                if lease.generation.load(Ordering::Acquire) != generation {
                    break 'collect;
                }
                fs::rename(result.frames.join(&name), merged.join(name))
                    .map_err(|e| format!("collect animation frame: {e}"))?;
            }
        }
        let next = lease.generation.load(Ordering::Acquire);
        if next != generation {
            fs::remove_dir_all(&work).map_err(|e| format!("animation retry cleanup: {e}"))?;
            generation = next;
            continue;
        }
        if cancel.is_cancelled() {
            return Err("animation processing cancelled".into());
        }
        progress(0, 1, attempt, &input, &merged, true)?;
        let next = lease.generation.load(Ordering::Acquire);
        if next != generation {
            fs::remove_dir_all(&work).map_err(|e| format!("animation retry cleanup: {e}"))?;
            generation = next;
            continue;
        }
        if cancel.is_cancelled() {
            return Err("animation processing cancelled".into());
        }
        return Ok(EngineResult {
            frames: merged,
            scale: request.scale,
        });
    }
}
