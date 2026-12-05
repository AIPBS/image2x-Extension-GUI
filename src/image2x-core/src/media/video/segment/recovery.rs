//! Reconstruct a segmented video pass without changing the legacy caches.

use std::collections::BTreeMap;
use std::ffi::OsString;
use std::fs::{self, OpenOptions};
use std::path::{Path, PathBuf};
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::scale::{self, Device, EngineRequest, EngineResult, Progress};

/// The caller-owned application, deadline and cancellation scope of one recovery.
pub(crate) struct Scope<'a> {
    pub application: &'a Path,
    pub deadline: Instant,
    pub cancellation: &'a Cancellation,
}

fn plan(request: &EngineRequest) -> Result<(u32, u32), String> {
    let scale = i32::try_from(request.scale).map_err(|_| "video scale is too large")?;
    match request.engine.as_str() {
        "waifu2x-converter" | "anime4k" if (1..=1024).contains(&request.scale) => {
            Ok((request.scale, request.scale))
        }
        "waifu2x-ncnn-vulkan" => {
            let plan = crate::engines::still::waifu2x::plan::plan(
                &crate::engines::still::waifu2x::plan::Waifu2xPlanRequest {
                    input_path: "input".into(),
                    directory: "work".into(),
                    base_name: "frame".into(),
                    extension: "png".into(),
                    scale: request.scale,
                    denoise: request.denoise,
                },
            )?;
            Ok((plan.scale, 2))
        }
        "realsr-ncnn-vulkan" => {
            let plan = crate::engines::still::real::realsr::plan(
                &crate::engines::still::real::realsr::RealsrPlanRequest {
                    input_path: "input".into(),
                    directory: "work".into(),
                    base_name: "frame".into(),
                    extension: "png".into(),
                    scale,
                    settings: None,
                },
            )?;
            Ok((plan.scale as u32, 4))
        }
        "srmd-ncnn-vulkan" | "srmd-cuda" | "waifu2x-caffe" => {
            let plan = crate::engines::still::srmd::plan::plan(
                &crate::engines::still::srmd::plan::SrmdPlanRequest {
                    input_path: "input".into(),
                    directory: "work".into(),
                    base_name: "frame".into(),
                    extension: "png".into(),
                    scale,
                    denoise: request.denoise,
                    model_path: "models".into(),
                    tta: request.tta,
                    devices: vec![crate::engines::still::srmd::plan::SrmdDevice {
                        gpu: None,
                        tile: 0,
                    }],
                },
            )?;
            Ok((plan.scale as u32, plan.initial_scale as u32))
        }
        "realcugan-ncnn-vulkan" => {
            let plan = crate::engines::still::real::realcugan::plan(
                &crate::engines::still::real::realcugan::RealcuganPlanRequest {
                    input_path: "input".into(),
                    directory: "work".into(),
                    base_name: "frame".into(),
                    extension: "png".into(),
                    scale,
                    denoise: request.denoise,
                    always_use_2x: request.always_use_2x,
                    settings: None,
                },
            )?;
            Ok((plan.scale as u32, plan.initial_scale as u32))
        }
        "realesrgan-ncnn-vulkan" => {
            let plan = crate::engines::still::realesrgan::plan::plan(
                &crate::engines::still::realesrgan::plan::RealEsrganPlanRequest {
                    input_path: "input".into(),
                    directory: "work".into(),
                    base_name: "frame".into(),
                    extension: "png".into(),
                    scale,
                    denoise: request.denoise,
                    anime: false,
                    model_index: 0,
                    tta: request.tta,
                    gpu_on_demand: true,
                    gpu: None,
                    tile: 0,
                    gpus: Vec::new(),
                    gpu_cursor: 0,
                },
            )?;
            let args = &plan
                .stages
                .first()
                .ok_or("video scale plan has no pass")?
                .args;
            let base = args
                .windows(2)
                .find(|pair| pair[0] == "-s")
                .ok_or("video scale plan has no pass scale")?[1]
                .parse::<u32>()
                .map_err(|_| "invalid video pass scale")?;
            Ok((plan.scale, base))
        }
        _ => Err("video cache recovery does not support this engine".into()),
    }
}

fn dimensions(path: &Path) -> Result<(u32, u32), String> {
    let file = fs::File::open(path).map_err(|e| format!("recovery frame: {e}"))?;
    let reader = png::Decoder::new(std::io::BufReader::new(file))
        .read_info()
        .map_err(|e| format!("invalid recovery PNG: {e}"))?;
    Ok((reader.info().width, reader.info().height))
}

fn copy_new(source: &Path, target: &Path) -> Result<(), String> {
    let mut input = fs::File::open(source).map_err(|e| format!("recovery input: {e}"))?;
    let mut output = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(target)
        .map_err(|e| format!("reserve recovery frame: {e}"))?;
    std::io::copy(&mut input, &mut output).map_err(|e| format!("copy recovery frame: {e}"))?;
    Ok(())
}

fn one_pass(
    request: &EngineRequest,
    root: PathBuf,
    input: PathBuf,
    count: usize,
    base: u32,
    factor: u32,
) -> EngineRequest {
    EngineRequest {
        id: request.id.clone(),
        engine: request.engine.clone(),
        input,
        workspace: root,
        expected_frames: count,
        scale: base,
        denoise: if factor == 1 { request.denoise } else { -1 },
        model: request.model.clone(),
        tta: request.tta,
        always_use_2x: request.always_use_2x,
        threads: request.threads.clone(),
        retry_count: request.retry_count,
        force_retry_count: request.force_retry_count,
        caffe: request.caffe.clone(),
        converter: request.converter.clone(),
        converter_devices: request.converter_devices.clone(),
        anime: request.anime.clone(),
    }
}

/// The input is a private copy of the uniquely owned and segment-matched cache.
/// Children and their pipe readers finish before the caller may clean this tree.
pub(crate) fn reconstruct(
    scope: &Scope<'_>,
    request: &EngineRequest,
    names: &[OsString],
    source_size: (u32, u32),
    select: &mut dyn FnMut(usize) -> Result<Device, String>,
    progress: Progress<'_>,
) -> Result<EngineResult, String> {
    let application = scope.application;
    let deadline = scope.deadline;
    let cancellation = scope.cancellation;
    if source_size.0 == 0 || source_size.1 == 0 {
        return Err("invalid source video dimensions".into());
    }
    let root =
        fs::canonicalize(&request.workspace).map_err(|e| format!("recovery workspace: {e}"))?;
    let input = fs::canonicalize(&request.input).map_err(|e| format!("recovery input: {e}"))?;
    if input == root || !input.starts_with(&root) {
        return Err("recovery input must be inside its owned workspace".into());
    }
    let (target, base) = plan(request)?;
    let mut levels = vec![1u32];
    while *levels.last().ok_or("invalid video scale plan")? < target {
        levels.push(
            levels
                .last()
                .ok_or("invalid video scale plan")?
                .checked_mul(base)
                .ok_or("video recovery scale overflow")?,
        );
    }
    if levels.last() != Some(&target) {
        return Err("invalid video recovery scale plan".into());
    }
    let mut groups: BTreeMap<usize, Vec<&OsString>> = BTreeMap::new();
    for name in names {
        let (width, height) = dimensions(&input.join(name))?;
        let level = levels
            .iter()
            .position(|factor| {
                source_size.0.checked_mul(*factor) == Some(width)
                    && source_size.1.checked_mul(*factor) == Some(height)
            })
            .ok_or("ambiguous video recovery dimensions; existing cache retained")?;
        groups.entry(level).or_default().push(name);
    }
    let output = root.join("recovered-frames");
    fs::create_dir(&output).map_err(|e| format!("reserve recovery output: {e}"))?;
    for (level, group) in groups {
        if cancellation.is_cancelled() {
            return Err("video recovery cancelled".into());
        }
        let mut source = input.clone();
        for pass in level..levels.len() - 1 {
            let pass_root = root.join(format!("recovery-{level}-{pass}"));
            fs::create_dir(&pass_root).map_err(|e| format!("reserve recovery pass: {e}"))?;
            let pass_input = pass_root.join("input");
            fs::create_dir(&pass_input).map_err(|e| format!("reserve recovery input: {e}"))?;
            for name in &group {
                copy_new(&source.join(name), &pass_input.join(name))?;
            }
            let pass_request = one_pass(
                request,
                pass_root,
                pass_input,
                group.len(),
                base,
                levels[pass],
            );
            let result = scale::run(
                application,
                &pass_request,
                deadline,
                cancellation,
                &mut |_| select(pass),
                &mut |_, _, attempt, source, output, complete| {
                    progress(pass, levels.len() - 1, attempt, source, output, complete)
                },
            )?;
            if result.scale != base {
                return Err("recovery pass scale differs from video plan".into());
            }
            source = result.frames;
        }
        for name in group {
            copy_new(&source.join(name), &output.join(name))?;
        }
    }
    Ok(EngineResult {
        frames: output,
        scale: target,
    })
}
