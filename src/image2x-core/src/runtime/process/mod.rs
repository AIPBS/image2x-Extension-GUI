// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
pub use crate::compat::engine_probe::run_engine_test;
use serde::Serialize;
use std::path::Path;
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
    run_command_inner(
        program,
        args,
        cwd,
        timeout_ms,
        output_path,
        &crate::ipc::cancel::frames::Cancellation::local(),
        false,
    )
    .0
}

pub(crate) fn run_command_cancellable(
    program: &str,
    args: &[String],
    cwd: &Path,
    timeout_ms: u64,
    output_path: Option<&Path>,
    cancellation: &crate::ipc::cancel::frames::Cancellation,
) -> (ProcessResult, bool) {
    run_command_inner(
        program,
        args,
        cwd,
        timeout_ms,
        output_path,
        cancellation,
        true,
    )
}

fn run_command_inner(
    program: &str,
    args: &[String],
    cwd: &Path,
    timeout_ms: u64,
    output_path: Option<&Path>,
    cancellation: &crate::ipc::cancel::frames::Cancellation,
    contain_tree: bool,
) -> (ProcessResult, bool) {
    let Some(deadline) = Instant::now().checked_add(Duration::from_millis(timeout_ms)) else {
        return (
            crate::engines::frame::pass::process::failure("process deadline is out of range"),
            true,
        );
    };
    let mut result = crate::engines::frame::pass::process::run_generic(
        Path::new(program),
        args,
        cwd,
        deadline,
        cancellation,
        contain_tree,
    );
    let mut cleanup_confirmed = !result.started || (contain_tree && result.finished);
    if contain_tree && !result.started && !cancellation.is_cancelled() {
        // A rejected pre-exec containment filter must not prevent normal
        // execution. Without it descendants can escape the process group, so
        // the image owner must retain outputs on every unsuccessful path.
        let containment_error = result.diagnostic;
        result = crate::engines::frame::pass::process::run_generic(
            Path::new(program),
            args,
            cwd,
            deadline,
            cancellation,
            false,
        );
        cleanup_confirmed = !result.started;
        if !result.started && !containment_error.is_empty() {
            result.diagnostic.push_str(&format!(
                "; contained start also failed: {containment_error}"
            ));
        }
    }
    if result.started && result.finished && !cancellation.is_cancelled() {
        result.output_valid = output_path
            .map(|path| {
                std::fs::metadata(path)
                    .map(|m| m.is_file() && m.len() > 0)
                    .unwrap_or(false)
            })
            .unwrap_or(true);
    }
    if result.started
        && result.finished
        && !result.timed_out
        && result.exit_code == Some(0)
        && !result.output_valid
        && result.diagnostic.is_empty()
    {
        result.diagnostic = "process completed without a non-empty output file".to_owned();
    }
    (result, cleanup_confirmed)
}
mod image;
pub(crate) use image::job::run_image_job_cancellable;
pub(crate) use image::job::run_image_job_in_scope;
pub(crate) use image::job::run_image_job_in_scope_with_allocator;

pub fn run_image_job(
    program: &str,
    cwd: &Path,
    stages: &[crate::ipc::protocol::ImageJobStage],
    timeout_ms: u64,
    retry_count: u32,
) -> ProcessResult {
    run_image_job_cancellable(
        program,
        cwd,
        stages,
        timeout_ms,
        retry_count,
        &crate::ipc::cancel::frames::Cancellation::local(),
        None,
    )
}
#[cfg(test)]
mod tests {
    use super::{run_command, run_engine_test, run_image_job};
    use crate::compat::engine_probe::reported_device;
    use crate::ipc::protocol::ImageJobStage;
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
