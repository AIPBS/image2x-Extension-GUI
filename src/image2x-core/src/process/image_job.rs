use super::{run_command, ProcessResult};
use crate::protocol::ImageJobStage;
use std::io;
use std::path::Path;

pub fn run_image_job(
    program: &str,
    cwd: &Path,
    stages: &[ImageJobStage],
    timeout_ms: u64,
    retry_count: u32,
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
        let mut completed = true;
        let mut owned = Vec::new();
        // Reserve every output exclusively before any engine can overwrite it.
        for stage in stages {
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
            last_result = run_command(
                program,
                &stage.args,
                cwd,
                timeout_ms,
                Some(&if Path::new(&stage.output_path).is_absolute() {
                    Path::new(&stage.output_path).to_path_buf()
                } else {
                    cwd.join(&stage.output_path)
                }),
            );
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
            return last_result;
        }
        if last_result.started && !last_result.finished {
            last_result
                .diagnostic
                .push_str("; outputs retained because process cleanup was not confirmed");
            return last_result;
        }
        if let Err(error) = clean_owned(&owned) {
            last_result.diagnostic.push_str(&format!("; {error}"));
            return last_result;
        }
    }
    last_result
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
