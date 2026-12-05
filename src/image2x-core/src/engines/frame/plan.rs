//! Planning for a single frame interpolation pass.
use serde::Deserialize;
use serde_json::{json, Value};

use crate::runtime::engine_identity::{self, Workload};

#[derive(Debug, Deserialize)]
pub struct FramePlan {
    engine_index: u32,
    model: String,
    options: Vec<String>,
    fps_multiple: u32,
    source_frames: u32,
    target_frames: u32,
    automatic_uhd: bool,
    input_path: String,
    output_path: String,
}

pub fn plan(request: &FramePlan) -> Result<Value, String> {
    let index = request.engine_index as usize;
    let selector = engine_identity::select(Workload::FrameInterpolation, index)
        .ok_or("unsupported frame engine")?;
    let engine = selector.engine;
    // RIFE and IFRNet take the model chosen by the user; CAIN and DAIN fix it.
    let model = if request.engine_index == 0 || request.engine_index == 3 {
        request.model.as_str()
    } else {
        selector.model
    };
    let multiplier = if request.engine_index == 2 {
        request.fps_multiple
    } else {
        2
    };
    let expected = request
        .source_frames
        .checked_mul(multiplier)
        .filter(|count| *count > 0)
        .ok_or("invalid frame count")?;
    if request.target_frames == 0 || request.fps_multiple == 0 {
        return Err("invalid frame target".into());
    }
    let mut args = vec![
        "-i".to_owned(),
        request.input_path.clone(),
        "-o".to_owned(),
        request.output_path.clone(),
        "-f".to_owned(),
        format!("%0{}d.png", request.target_frames.to_string().len()),
    ];
    args.extend(request.options.iter().cloned());
    if request.engine_index == 0 && request.automatic_uhd && !args.iter().any(|arg| arg == "-u") {
        args.push("-u".into());
    }
    Ok(json!({"engine": engine, "model": model, "args": args,
              "expected_frames": expected, "initial_multiplier": multiplier}))
}
