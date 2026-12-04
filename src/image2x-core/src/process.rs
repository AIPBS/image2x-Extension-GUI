// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
pub use crate::engine_probe::run_engine_test;
use serde::Serialize;
use std::io::{self, Read};
use std::path::Path;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Arc};
use std::thread::{self, sleep};
use std::time::{Duration, Instant};
#[derive(Debug, Serialize)]
pub struct ProcessResult {
    pub started: bool,
    pub finished: bool,
    pub exit_code: Option<i32>,
    pub timed_out: bool,
    pub output_valid: bool,
    pub stdout: String,
    pub stderr: String,
    pub diagnostic: String,
}
mod result;
#[derive(Debug, Serialize)]
pub struct EngineTestResult {
    pub started: bool,
    pub finished: bool,
    pub output_valid: bool,
    pub device_accepted: bool,
    pub passed: bool,
    pub exit_code: Option<i32>,
    pub device_name: String,
    pub diagnostic: String,
    pub stdout: String,
    pub stderr: String,
}
pub fn run_command(
    program: &str,
    args: &[String],
    cwd: &Path,
    timeout_ms: u64,
    output_path: Option<&Path>,
) -> ProcessResult {
    run_command_with_environment(program, args, cwd, timeout_ms, output_path, &[])
}
mod image_job;
pub use image_job::run_image_job;
fn run_command_with_environment(
    program: &str,
    args: &[String],
    cwd: &Path,
    timeout_ms: u64,
    output_path: Option<&Path>,
    environment: &[(String, String)],
) -> ProcessResult {
    let mut command = Command::new(program);
    command
        .args(args)
        .current_dir(cwd)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    command.envs(environment.iter().map(|(name, value)| (name, value)));
    #[cfg(unix)]
    {
        use std::os::unix::process::CommandExt;
        // The child leads a private group so timeout signals cannot hit the core.
        command.process_group(0);
    }
    #[cfg(windows)]
    let (child_result, job) = match crate::windows_job::spawn(&mut command) {
        Ok((child, job)) => (Ok(child), Some(job)),
        Err(error) => (Err(error), None),
    };
    #[cfg(not(windows))]
    let child_result = command.spawn();
    let mut child = match child_result {
        Ok(child) => child,
        Err(error) => {
            return ProcessResult {
                started: false,
                finished: false,
                exit_code: None,
                timed_out: false,
                output_valid: false,
                stdout: String::new(),
                stderr: String::new(),
                diagnostic: error.to_string(),
            };
        }
    };
    let stopped = Arc::new(AtomicBool::new(false));
    // Pipes must be read concurrently: either full kernel buffer can otherwise
    // block the child before it exits. Reader threads own the pipe handles.
    let readers = child
        .stdout
        .take()
        .zip(child.stderr.take())
        .ok_or_else(|| io::Error::new(io::ErrorKind::BrokenPipe, "child output pipes unavailable"))
        .and_then(|(stdout, stderr)| {
            nonblocking(&stdout)?;
            nonblocking(&stderr)?;
            Ok((
                start_reader(stdout, Arc::clone(&stopped))?,
                start_reader(stderr, Arc::clone(&stopped))?,
            ))
        });
    let (stdout, stderr) = match readers {
        Ok(readers) => readers,
        Err(error) => {
            stopped.store(true, Ordering::Release);
            #[cfg(windows)]
            if let Some(job) = &job {
                let _ = job.terminate();
            }
            let group_error = terminate_group(child.id()).err();
            let _ = child.kill();
            let _ = child.wait();
            return ProcessResult {
                started: true,
                finished: false,
                exit_code: None,
                timed_out: false,
                output_valid: false,
                stdout: String::new(),
                stderr: String::new(),
                diagnostic: format!(
                    "pipe reader startup failed: {error}; group termination: {group_error:?}"
                ),
            };
        }
    };
    let deadline = Instant::now() + Duration::from_millis(timeout_ms);
    let mut timed_out = false;
    let status = loop {
        match child.try_wait() {
            Ok(Some(status)) => break terminate_group(child.id()).map(|()| status),
            Ok(None) if Instant::now() >= deadline => {
                timed_out = true;
                let group_result = terminate_group(child.id());
                let _ = child.kill();
                let status = child.wait();
                break group_result.and(status);
            }
            Ok(None) => sleep(Duration::from_millis(10)),
            Err(error) => {
                let group_result = terminate_group(child.id());
                let _ = child.kill();
                let _ = child.wait();
                break Err(group_result.err().unwrap_or(error));
            }
        }
    };
    #[cfg(windows)]
    let status = status.and_then(|status| {
        job.as_ref()
            .ok_or_else(|| io::Error::other("process job missing"))?
            .terminate()
            .map(|()| status)
    });
    // Once the child is reaped, allow readers to drain buffered bytes but not
    // wait forever for a descendant that inherited a pipe's write end.
    stopped.store(true, Ordering::Release);
    let stdout = stdout.recv_timeout(Duration::from_millis(500));
    let stderr = stderr.recv_timeout(Duration::from_millis(500));
    let output = status.and_then(|status| {
        let stdout = stdout.map_err(|error| io::Error::new(io::ErrorKind::TimedOut, error))??;
        let stderr = stderr.map_err(|error| io::Error::new(io::ErrorKind::TimedOut, error))??;
        Ok((status, stdout, stderr))
    });
    let (status, (stdout, stdout_truncated), (stderr, stderr_truncated)) = match output {
        Ok(output) => output,
        Err(error) => {
            return ProcessResult {
                started: true,
                finished: false,
                exit_code: None,
                timed_out,
                output_valid: false,
                stdout: String::new(),
                stderr: String::new(),
                diagnostic: error.to_string(),
            };
        }
    };
    let output_valid = output_path.map(is_nonempty_file).unwrap_or(true);
    let exit_code = status.code();
    let mut diagnostic = if timed_out {
        "process exceeded its deadline".to_owned()
    } else if !status.success() {
        format!("process exited with code {:?}", exit_code)
    } else if !output_valid {
        "process completed without a non-empty output file".to_owned()
    } else {
        String::new()
    };
    if stdout_truncated || stderr_truncated {
        if !diagnostic.is_empty() {
            diagnostic.push_str("; ");
        }
        diagnostic.push_str("process output truncated to 1 MiB per stream");
    }
    ProcessResult {
        started: true,
        finished: true,
        exit_code,
        timed_out,
        output_valid,
        stdout: String::from_utf8_lossy(&stdout).into_owned(),
        stderr: String::from_utf8_lossy(&stderr).into_owned(),
        diagnostic,
    }
}
#[cfg(unix)]
fn terminate_group(id: u32) -> io::Result<()> {
    extern "C" {
        fn kill(pid: i32, signal: i32) -> i32;
    }
    // Negative PID addresses only the child's group, before its leader is reaped.
    // SAFETY: kill takes integer arguments and accesses no Rust memory.
    if unsafe { kill(-(id as i32), 9) } == 0 {
        return Ok(());
    }
    let error = io::Error::last_os_error();
    if error.raw_os_error() == Some(3) {
        Ok(())
    } else {
        Err(error)
    }
}
#[cfg(not(unix))]
fn terminate_group(_id: u32) -> io::Result<()> {
    Ok(())
}
#[cfg(unix)]
fn nonblocking(pipe: &impl std::os::fd::AsRawFd) -> io::Result<()> {
    extern "C" {
        fn fcntl(fd: i32, command: i32, ...) -> i32;
    }
    #[cfg(target_os = "linux")]
    const NONBLOCK: i32 = 0x800;
    #[cfg(not(target_os = "linux"))]
    const NONBLOCK: i32 = 0x4;
    // Nonblocking reads let workers release pipe descriptors even if a
    // descendant retains a writer after the supervised child is reaped.
    // SAFETY: the pipe owns a valid descriptor and fcntl uses integer arguments.
    let flags = unsafe { fcntl(pipe.as_raw_fd(), 3) };
    if flags < 0 || unsafe { fcntl(pipe.as_raw_fd(), 4, flags | NONBLOCK) } < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}
#[cfg(not(unix))]
fn nonblocking(_pipe: &impl Read) -> io::Result<()> {
    Ok(())
}
type CapturedOutput = io::Result<(Vec<u8>, bool)>;

fn start_reader(
    mut pipe: impl Read + Send + 'static,
    stopped: Arc<AtomicBool>,
) -> io::Result<mpsc::Receiver<CapturedOutput>> {
    let (sender, receiver) = mpsc::sync_channel(1);
    thread::Builder::new().spawn(move || {
        let result = (|| {
            let mut captured = Vec::new();
            let mut buffer = [0; 8192];
            let mut truncated = false;
            let mut cleanup_deadline = None;
            loop {
                if stopped.load(Ordering::Acquire) {
                    let deadline = *cleanup_deadline
                        .get_or_insert_with(|| Instant::now() + Duration::from_millis(200));
                    if Instant::now() >= deadline {
                        break;
                    }
                }
                match pipe.read(&mut buffer) {
                    Ok(0) => break,
                    Ok(count) => {
                        let remaining = (1024 * 1024_usize).saturating_sub(captured.len());
                        captured.extend_from_slice(&buffer[..count.min(remaining)]);
                        truncated |= count > remaining;
                    }
                    Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
                    Err(error) if error.kind() == io::ErrorKind::WouldBlock => {
                        if stopped.load(Ordering::Acquire) {
                            break;
                        }
                        sleep(Duration::from_millis(10));
                    }
                    Err(error) => return Err(error),
                }
            }
            Ok((captured, truncated))
        })();
        // If the supervisor has timed out, dropping the receiver is harmless.
        let _ = sender.send(result);
    })?;
    Ok(receiver)
}
fn is_nonempty_file(path: &Path) -> bool {
    std::fs::metadata(path)
        .map(|metadata| metadata.is_file() && metadata.len() > 0)
        .unwrap_or(false)
}
#[cfg(test)]
mod tests {
    use super::{run_command, run_engine_test, run_image_job};
    use crate::engine_probe::reported_device;
    use crate::protocol::ImageJobStage;
    use std::path::Path;
    fn test_directory(name: &str) -> std::path::PathBuf {
        let path = std::path::PathBuf::from(format!(
            "/tmp/opencode/i2/process-test-{}-{name}",
            std::process::id()
        ));
        std::fs::create_dir_all(&path).expect("test directory should be created");
        path
    }
    #[test]
    fn missing_program_is_reported_without_panic() {
        let result = run_command(
            "/image2x/program/does-not-exist",
            &[],
            Path::new("/tmp"),
            100,
            None,
        );
        assert!(!result.started);
        assert!(!result.diagnostic.is_empty());
    }
    #[test]
    fn parses_vulkan_device_from_engine_output() {
        let device = reported_device("[0 llvmpipe (LLVM 18.1.3)] queueC=0", "", &[]).unwrap();
        assert_eq!(device, "llvmpipe (LLVM 18.1.3)");
    }
    #[test]
    fn parses_vulkan_device_with_multiple_spaces_before_queue() {
        let device = reported_device(
            "[0 llvmpipe (LLVM 21.1.8, 256 bits)]  queueC=0[1]  queueG=0",
            "",
            &[],
        )
        .unwrap();
        assert_eq!(device, "llvmpipe (LLVM 21.1.8, 256 bits)");
    }
    #[test]
    fn engine_test_requires_the_requested_device_class() {
        let directory = test_directory("software-device");
        let result = run_engine_test(
            "/bin/sh",
            &[
                "-c".to_owned(),
                "printf '[0 llvmpipe] queueC=0\\n'; printf x > output.png".to_owned(),
            ],
            &directory,
            1000,
            &directory.join("output.png"),
            "software_cpu",
        );
        assert!(result.passed);
        std::fs::remove_dir_all(directory).expect("test directory should be removed");
    }
    #[test]
    fn image_job_retries_stages_and_validates_outputs() {
        let directory = test_directory("image-job");
        let input = directory.join("input.png");
        let output = directory.join("output.png");
        std::fs::write(&input, b"input").expect("job input should be created");
        let stage = ImageJobStage {
            input_path: input.to_string_lossy().into_owned(),
            output_path: output.to_string_lossy().into_owned(),
            args: vec![
                "-c".to_owned(),
                "printf output > \"$1\"".to_owned(),
                "fake-engine".to_owned(),
                output.to_string_lossy().into_owned(),
            ],
        };
        let result = run_image_job("/bin/sh", &directory, &[stage], 1000, 1);
        assert!(result.started);
        assert!(result.finished);
        assert_eq!(result.exit_code, Some(0));
        assert!(result.output_valid);
        std::fs::remove_dir_all(directory).expect("test directory should be removed");
    }
}
