use super::{run_command_cancellable, ProcessResult};
use crate::frame_cancel::Cancellation;
use crate::protocol::ImageJobStage;
use std::io;
use std::path::Path;

pub(crate) fn run_image_job_cancellable(
    program: &str,
    cwd: &Path,
    stages: &[ImageJobStage],
    timeout_ms: u64,
    retry_count: u32,
    cancellation: &Cancellation,
) -> ProcessResult {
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
                    last_result = crate::frame_process::failure(format!(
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
        for stage in stages {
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
            let (result, stage_cleanup_confirmed) = run_command_cancellable(
                program,
                &stage.args,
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
                last_result.diagnostic.push_str(
                    "process tree cleanup was not confirmed; outputs retained"
                );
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
            // Commit success while the reservation is still held so a concurrent
            // cancellation cannot win after the owned outputs are released.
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

fn cancelled(mut result: ProcessResult) -> ProcessResult {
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
