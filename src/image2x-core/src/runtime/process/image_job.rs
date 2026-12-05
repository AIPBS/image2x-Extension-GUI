use super::{run_command_cancellable, ProcessResult};
use crate::ipc::frame_cancel::Cancellation;
use crate::ipc::protocol::ImageJobStage;
use std::io;
use std::path::Path;

pub(super) type StageAllocator<'a> =
    &'a mut dyn FnMut(usize, &ImageJobStage) -> Result<Vec<String>, String>;

struct ImageJobRequest<'a, 'b> {
    program: &'b str,
    cwd: &'b Path,
    stages: &'b [ImageJobStage],
    timeout_ms: u64,
    retry_count: u32,
    cancellation: &'b Cancellation,
    complete: bool,
    gpu_lease: Option<&'b crate::engines::srmd_gpu::Lease>,
    allocator: Option<StageAllocator<'a>>,
}

pub(crate) fn run_image_job_cancellable(
    program: &str,
    cwd: &Path,
    stages: &[ImageJobStage],
    timeout_ms: u64,
    retry_count: u32,
    cancellation: &Cancellation,
    gpu_lease: Option<&crate::engines::srmd_gpu::Lease>,
) -> ProcessResult {
    run_image_job(ImageJobRequest {
        program,
        cwd,
        stages,
        timeout_ms,
        retry_count,
        cancellation,
        complete: true,
        gpu_lease,
        allocator: None,
    })
}

/// Runs stages under a caller-owned reservation, leaving completion to the caller.
pub(crate) fn run_image_job_in_scope(
    program: &str,
    cwd: &Path,
    stages: &[ImageJobStage],
    timeout_ms: u64,
    retry_count: u32,
    cancellation: &Cancellation,
) -> ProcessResult {
    run_image_job_in_scope_with_allocator(
        program,
        cwd,
        stages,
        timeout_ms,
        retry_count,
        cancellation,
        None,
    )
}

/// Runs stages under a caller-owned reservation, allocating arguments per attempt.
pub(crate) fn run_image_job_in_scope_with_allocator(
    program: &str,
    cwd: &Path,
    stages: &[ImageJobStage],
    timeout_ms: u64,
    retry_count: u32,
    cancellation: &Cancellation,
    allocator: Option<StageAllocator<'_>>,
) -> ProcessResult {
    run_image_job(ImageJobRequest {
        program,
        cwd,
        stages,
        timeout_ms,
        retry_count,
        cancellation,
        complete: false,
        gpu_lease: None,
        allocator,
    })
}

fn run_image_job(request: ImageJobRequest<'_, '_>) -> ProcessResult {
    let ImageJobRequest {
        program,
        cwd,
        stages,
        timeout_ms,
        retry_count,
        cancellation,
        complete,
        gpu_lease,
        mut allocator,
    } = request;
    if !stages.is_empty()
        && !stages.iter().any(|stage| {
            !stage.args.iter().any(|arg| arg == &stage.output_path)
                || stage.args.iter().any(|arg| {
                    stages.iter().any(|other| {
                        !other.output_path.is_empty()
                            && arg != &other.output_path
                            && arg.contains(&other.output_path)
                    })
                })
        })
    {
        return super::image_direct::run_staged(super::image_direct::StagedJob {
            program,
            cwd,
            stages,
            timeout_ms,
            retry_count,
            cancellation,
            complete,
            gpu_lease,
            allocator,
        });
    }
    // Opaque arguments retain their original semantics and exclusive reservations.
    let mut devices = vec![None; stages.len()];
    let mut last_result = ProcessResult {
        started: false,
        finished: false,
        exit_code: None,
        timed_out: false,
        output_valid: false,
        stdout: String::new(),
        stderr: String::new(),
        diagnostic: "image job has no stages".to_owned(),
    };
    for _attempt in 0..=retry_count {
        if cancellation.is_cancelled() {
            return cancelled(last_result);
        }
        let mut completed = true;
        let mut terminal = false;
        let mut cleanup_confirmed = true;
        let mut owned = Vec::new();
        // Reserve every output exclusively before any engine can overwrite it.
        for stage in stages {
            if cancellation.is_cancelled() {
                last_result = cancelled(last_result);
                completed = false;
                break;
            }
            let path = if Path::new(&stage.output_path).is_absolute() {
                Path::new(&stage.output_path).to_path_buf()
            } else {
                cwd.join(&stage.output_path)
            };
            match std::fs::OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&path)
                .and_then(|file| file.metadata())
            {
                Ok(metadata) => owned.push((path, metadata)),
                Err(error) => {
                    last_result = crate::engines::frame_process::failure(format!(
                        "cannot reserve image output {}: {error}",
                        path.display()
                    ));
                    completed = false;
                    break;
                }
            }
        }
        if !completed {
            if let Err(error) = clean_owned(&owned) {
                last_result.diagnostic.push_str(&format!("; {error}"));
            }
            return last_result;
        }
        for (stage_index, stage) in stages.iter().enumerate() {
            if cancellation.is_cancelled() {
                last_result = cancelled(last_result);
                completed = false;
                break;
            }
            let input = Path::new(&stage.input_path);
            let input = if input.is_absolute() {
                input.to_path_buf()
            } else {
                cwd.join(input)
            };
            if !input.is_file() {
                last_result = ProcessResult {
                    started: false,
                    finished: false,
                    exit_code: None,
                    timed_out: false,
                    output_valid: false,
                    stdout: String::new(),
                    stderr: String::new(),
                    diagnostic: format!("input image is unavailable: {}", stage.input_path),
                };
                completed = false;
                break;
            }
            let mut args = stage.args.clone();
            if let Some(lease) = gpu_lease {
                if devices[stage_index].is_none() {
                    match lease.request(stage_index, cancellation, timeout_ms) {
                        Ok(device) => devices[stage_index] = Some(device),
                        Err(message) => {
                            last_result = crate::engines::frame_process::failure(message);
                            completed = false;
                            terminal = true;
                            break;
                        }
                    }
                }
                let mut retained = Vec::new();
                let mut index = 0;
                while index < args.len() {
                    if args[index] == "-g" || args[index] == "-t" {
                        index += 2;
                    } else {
                        retained.push(args[index].clone());
                        index += 1;
                    }
                }
                if let Some((gpu, tile)) = &devices[stage_index] {
                    retained.extend(["-g".into(), gpu.clone(), "-t".into(), tile.clone()]);
                }
                args = retained;
            }
            if let Some(allocate) = allocator.as_deref_mut() {
                match allocate(stage_index, stage) {
                    Ok(allocated) => args = allocated,
                    Err(error) => {
                        last_result = crate::engines::frame_process::failure(error);
                        completed = false;
                        terminal = true;
                        break;
                    }
                }
            }
            let (result, stage_cleanup_confirmed) = run_command_cancellable(
                program,
                &args,
                cwd,
                timeout_ms,
                Some(&if Path::new(&stage.output_path).is_absolute() {
                    Path::new(&stage.output_path).to_path_buf()
                } else {
                    cwd.join(&stage.output_path)
                }),
                cancellation,
            );
            last_result = result;
            cleanup_confirmed &= stage_cleanup_confirmed;
            if !cleanup_confirmed {
                last_result.output_valid = false;
                if !last_result.diagnostic.is_empty() {
                    last_result.diagnostic.push_str("; ");
                }
                last_result
                    .diagnostic
                    .push_str("process tree cleanup was not confirmed; outputs retained");
                return last_result;
            }
            if cancellation.is_cancelled() {
                last_result = cancelled(last_result);
                completed = false;
                break;
            }
            if !last_result.started
                || !last_result.finished
                || last_result.timed_out
                || last_result.exit_code != Some(0)
                || !last_result.output_valid
            {
                completed = false;
                break;
            }
        }
        if completed {
            if !complete {
                if cancellation.is_cancelled() {
                    last_result = cancelled(last_result);
                    terminal = true;
                } else {
                    return last_result;
                }
            } else {
                // Commit success before releasing the owned outputs.
                match cancellation.try_complete() {
                    Ok(false) => return last_result,
                    Ok(true) => last_result = cancelled(last_result),
                    Err(error) => {
                        last_result.output_valid = false;
                        if !last_result.diagnostic.is_empty() {
                            last_result.diagnostic.push_str("; ");
                        }
                        last_result.diagnostic.push_str(&format!(
                            "image job completion could not be confirmed: {error}"
                        ));
                    }
                }
                terminal = true;
            }
        }
        if !cleanup_confirmed || (last_result.started && !last_result.finished) {
            last_result
                .diagnostic
                .push_str("; outputs retained because process cleanup was not confirmed");
            return last_result;
        }
        if let Err(error) = clean_owned(&owned) {
            last_result.diagnostic.push_str(&format!("; {error}"));
            return last_result;
        }
        if terminal {
            return last_result;
        }
        if cancellation.is_cancelled() {
            if !last_result.diagnostic.contains("image job cancelled") {
                last_result = cancelled(last_result);
            }
            return last_result;
        }
    }
    last_result
}

pub(super) fn cancelled(mut result: ProcessResult) -> ProcessResult {
    result.output_valid = false;
    if !result.diagnostic.is_empty() {
        result.diagnostic.push_str("; ");
    }
    result.diagnostic.push_str("image job cancelled");
    result
}
#[cfg(unix)]
fn clean_owned(files: &[(std::path::PathBuf, std::fs::Metadata)]) -> io::Result<()> {
    use std::os::unix::fs::MetadataExt;
    for (path, original) in files {
        let current = match std::fs::symlink_metadata(path) {
            Ok(metadata) => metadata,
            Err(error) if error.kind() == io::ErrorKind::NotFound => continue,
            Err(error) => return Err(error),
        };
        if current.dev() != original.dev() || current.ino() != original.ino() {
            return Err(io::Error::other(format!(
                "image output changed ownership: {}",
                path.display()
            )));
        }
        std::fs::remove_file(path)?;
    }
    Ok(())
}
#[cfg(not(unix))]
fn clean_owned(_files: &[(std::path::PathBuf, std::fs::Metadata)]) -> io::Result<()> {
    Err(io::Error::other(
        "image output cleanup is unavailable on this platform",
    ))
}
