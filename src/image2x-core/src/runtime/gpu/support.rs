//! Bounded execution of the bundled GPU support diagnostic.

use std::io;
use std::path::Path;
use std::time::{Duration, Instant};

use crate::engines::frame::pass::process;
use crate::ipc::cancel::frames::Cancellation;

pub(crate) fn diagnose(application_directory: &Path) -> io::Result<String> {
    let helper = application_directory.join("tools/gpu-driver-helper");
    let args = vec!["diagnose".to_owned(), "--json".to_owned()];
    // The supervisor owns the process group through completion or its deadline,
    // even if the requesting dialog disconnects.
    let result = process::run(
        &helper,
        &args,
        application_directory,
        Instant::now() + Duration::from_secs(30),
        &Cancellation::local(),
    );
    if !result.started || !result.finished || result.timed_out || result.exit_code != Some(0) {
        let details = [
            result.diagnostic.trim(),
            result.stdout.trim(),
            result.stderr.trim(),
        ]
        .into_iter()
        .filter(|text| !text.is_empty())
        .collect::<Vec<_>>()
        .join("\n");
        return Err(io::Error::other(format!(
            "GPU support diagnosis failed: {details}"
        )));
    }
    if result.stdout.trim().is_empty() {
        return Err(io::Error::other("GPU support diagnosis returned no output"));
    }
    Ok(result.stdout)
}
