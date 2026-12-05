//! Validate image probe artifacts before reporting compatibility.

use crate::ipc::frame_cancel::Cancellation;
use std::path::Path;
use std::time::{Duration, Instant};

pub(crate) fn verify(
    application: &Path,
    output: &Path,
    cancel: &Cancellation,
) -> Result<(), String> {
    if output
        .extension()
        .is_some_and(|ext| ext.eq_ignore_ascii_case("png"))
    {
        let file = std::fs::File::open(output).map_err(|e| e.to_string())?;
        let mut reader = png::Decoder::new(file)
            .read_info()
            .map_err(|e| e.to_string())?;
        if reader.output_buffer_size() > 64 * 1024 * 1024 {
            return Err("probe image exceeds the decode size limit".into());
        }
        let mut pixels = vec![0; reader.output_buffer_size()];
        reader.next_frame(&mut pixels).map_err(|e| e.to_string())?;
        return Ok(());
    }
    let args = vec![
        "-format".into(),
        "%w:%h".into(),
        output.to_string_lossy().into_owned(),
    ];
    // The supervisor retains the child and its pipes until exit or cancellation.
    let result = crate::engines::frame_process::run(
        &application.join("identify_waifu2xEX.exe"),
        &args,
        application,
        Instant::now() + Duration::from_secs(30),
        cancel,
    );
    let dimensions = result
        .stdout
        .trim()
        .split_once(':')
        .and_then(|(w, h)| Some((w.parse::<u32>().ok()?, h.parse::<u32>().ok()?)));
    if result.started
        && result.finished
        && !result.timed_out
        && result.exit_code == Some(0)
        && result.diagnostic.is_empty()
        && dimensions.is_some_and(|(w, h)| w > 0 && h > 0)
    {
        Ok(())
    } else {
        Err(format!(
            "unable to decode output image: {}",
            result.diagnostic
        ))
    }
}
