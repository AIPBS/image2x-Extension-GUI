//! Validate legacy segment ownership and frame geometry without modifying it.

use std::ffi::OsString;
use std::path::Path;
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::media::VideoMediaRequest;
use crate::media::video::segment::scale::{RecoveryEvidence, Segment};

pub(crate) struct Context<'a> {
    pub input: &'a str,
    pub source: &'a Path,
    pub workspace: &'a Path,
    pub checkpoint: &'a Path,
    pub fps: &'a str,
    pub digits: u32,
    pub timeout_ms: u64,
    pub duration: i32,
    pub segment_duration: i32,
    pub width: u32,
    pub height: u32,
    pub deadline: Instant,
    pub cancel: &'a Cancellation,
}

fn text(path: &Path) -> Result<String, String> {
    path.to_str()
        .map(str::to_owned)
        .ok_or_else(|| "video path is not UTF-8".into())
}

pub(crate) fn inspect(
    context: &Context<'_>,
    segment: &Segment,
    input: &Path,
    scaled: &Path,
    expected: &[OsString],
) -> Result<RecoveryEvidence, String> {
    let evidence = context
        .workspace
        .join(format!("evidence-{}", segment.start));
    std::fs::create_dir(&evidence).map_err(|e| format!("video recovery evidence: {e}"))?;
    crate::media::video::media::run_scoped(
        &VideoMediaRequest::ExtractFrames {
            input_path: context.input.into(),
            output_directory: text(&evidence)?,
            fps: context.fps.into(),
            digits: context.digits,
            start_seconds: Some(segment.start as u32),
            duration_seconds: Some(segment.duration as u32),
            timeout_ms: context.timeout_ms,
        },
        context.deadline,
        context.cancel,
    )?;
    let mut actual = std::fs::read_dir(&evidence)
        .map_err(|e| format!("video evidence: {e}"))?
        .map(|entry| entry.map(|entry| entry.file_name()))
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("video evidence: {e}"))?;
    actual.sort();
    if actual != expected {
        return Ok(RecoveryEvidence::Unproven(
            "cached frames do not match the source segment".into(),
        ));
    }
    let plan = crate::media::video::orchestration::next(
        &crate::media::video::orchestration::SegmentRequest {
            path: text(context.checkpoint)?,
            duration: context.duration,
            segment_duration: context.segment_duration,
        },
    )?;
    let assembling = plan["stage"].as_str() == Some("assemble");
    let source_time = std::fs::metadata(context.source)
        .and_then(|m| m.modified())
        .map_err(|e| e.to_string())?;
    let mut scaled_factor = None;
    let mut originals_proven = 0usize;
    for name in expected {
        let original = input.join(name);
        let scaled_path = scaled.join(name);
        if original.is_file()
            && crate::media::video::real::legacy::frame_scale(
                &original,
                context.width,
                context.height,
            )? == Some(1)
        {
            if !crate::media::video::real::legacy::same_bytes(
                &original,
                &evidence.join(name),
                context.deadline,
                context.cancel,
            )? {
                return Ok(RecoveryEvidence::Unproven(
                    "cached source frames differ from the current segment".into(),
                ));
            }
            originals_proven += 1;
        }
        let cached = if original.is_file() && !assembling {
            original
        } else {
            scaled_path.clone()
        };
        if std::fs::metadata(&cached)
            .and_then(|m| m.modified())
            .map_err(|e| e.to_string())?
            < source_time
        {
            return Ok(RecoveryEvidence::Unproven(
                "cached frames predate the source".into(),
            ));
        }
        if crate::media::video::real::legacy::frame_scale(&cached, context.width, context.height)?
            .is_none()
        {
            return Ok(RecoveryEvidence::Unproven(
                "cached frame dimensions are incompatible".into(),
            ));
        }
        if assembling {
            let Some(factor) = crate::media::video::real::legacy::frame_scale(
                &scaled_path,
                context.width,
                context.height,
            )?
            else {
                return Ok(RecoveryEvidence::Unproven(
                    "scaled frame dimensions are incompatible".into(),
                ));
            };
            if scaled_factor.is_some_and(|previous| previous != factor) {
                return Ok(RecoveryEvidence::Unproven(
                    "scaled frame dimensions disagree".into(),
                ));
            }
            scaled_factor = Some(factor);
        }
    }
    if originals_proven == 0 {
        return Ok(RecoveryEvidence::Unproven(
            "cached segment has no verifiable original frames".into(),
        ));
    }
    Ok(RecoveryEvidence::Proven(context.width, context.height))
}
