//! Cleanup-aware supervision of still-image conversion.
use crate::ipc::cancel::frames::Cancellation;
use crate::runtime::process::ProcessResult;
use std::path::Path;
use std::time::Instant;

pub(crate) fn run_image_conversion(
    program: &Path,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
) -> (ProcessResult, bool) {
    // The supervised process group must be reaped before output can be removed.
    let mut result = super::run_inner(
        super::Invocation {
            program,
            args,
            cwd,
            deadline,
            cancellation,
        },
        &[],
        None,
        true,
        true,
    );
    let mut confirmed = !result.started || result.finished;
    if !result.started && !cancellation.is_cancelled() {
        // An uncontained child may leave descendants writing after it exits.
        let contained_error = result.diagnostic;
        result = super::run_inner(
            super::Invocation {
                program,
                args,
                cwd,
                deadline,
                cancellation,
            },
            &[],
            None,
            true,
            false,
        );
        confirmed = !result.started;
        if !result.started && !contained_error.is_empty() {
            result
                .diagnostic
                .push_str(&format!("; contained start also failed: {contained_error}"));
        }
    }
    (result, confirmed)
}
