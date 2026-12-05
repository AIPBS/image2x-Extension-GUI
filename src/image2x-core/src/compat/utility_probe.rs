// Copyright (C) 2026 AIPEAC
// Licensed under the GNU Affero General Public License, version 3 or later.

use std::fs::{self, File};
use std::io;
use std::path::{Path, PathBuf};

use crate::ipc::cancel::frames::Cancellation;
use crate::runtime::process::ProcessResult;
use std::time::{Duration, Instant};

fn run(
    cancel: &Cancellation,
    program: &str,
    args: &[&str],
    cwd: &Path,
    timeout: u64,
) -> ProcessResult {
    // The supervisor owns the process group and drains its pipes until reaped.
    crate::engines::frame::pass::process::run(
        Path::new(program),
        &args.iter().map(|s| (*s).to_owned()).collect::<Vec<_>>(),
        cwd,
        Instant::now() + Duration::from_millis(timeout),
        cancel,
    )
}

fn success(result: &ProcessResult) -> bool {
    result.started && result.finished && !result.timed_out && result.exit_code == Some(0)
}

fn nonempty(path: &Path) -> bool {
    fs::metadata(path).is_ok_and(|metadata| metadata.len() > 0)
}

pub(crate) fn guidance(kind: &str) -> String {
    let policy = guidance_policy(kind);
    let package = policy["package"].as_str().unwrap_or("");
    if policy["available"].as_bool().unwrap_or(false) {
        format!("The installed '{package}' package did not pass its functional check.")
    } else {
        format!("Install package '{package}' with your package manager.")
    }
}

pub(crate) fn guidance_policy(kind: &str) -> serde_json::Value {
    let (programs, package) = match kind {
        "apng" => (&["apngasm", "apngdis"][..], "apngasm and apngdis"),
        "ffmpeg" => (&["ffmpeg"][..], "ffmpeg"),
        "ffprobe" => (&["ffprobe"][..], "ffmpeg"),
        "imagemagick" => (&["convert"][..], "imagemagick"),
        "gifsicle" => (&["gifsicle"][..], "gifsicle"),
        "sox" => (&["sox"][..], "sox"),
        _ => return serde_json::Value::Null,
    };
    let available = |program: &str| {
        std::env::var_os("PATH").is_some_and(|value| {
            std::env::split_paths(&value).any(|dir| {
                let file = dir.join(program);
                file.is_file() && crate::runtime::is_executable(&file)
            })
        })
    };
    let found = programs.iter().all(|program| available(program));
    let code = match (kind, found) {
        ("apng", true) => "apng_installed",
        ("apng", false) => "apng_missing",
        (_, true) => "package_installed",
        (_, false) => "package_missing",
    };
    serde_json::json!({"kind":kind, "package":package, "available":found, "code":code})
}

fn png(path: &Path, color: u8) -> Result<(), String> {
    let file = File::create(path).map_err(|e| e.to_string())?;
    let mut encoder = png::Encoder::new(file, 1, 1);
    encoder.set_color(png::ColorType::Rgb);
    encoder.set_depth(png::BitDepth::Eight);
    let mut writer = encoder.write_header().map_err(|e| e.to_string())?;
    writer
        .write_image_data(&[color, color, color])
        .map_err(|e| e.to_string())
}

fn remove(path: &Path) -> Result<(), String> {
    match fs::remove_file(path) {
        Ok(()) => Ok(()),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(format!("{}: {e}", path.display())),
    }
}

pub(crate) fn probe(kind: &str, directory: &Path, input: &Path) -> Result<bool, String> {
    probe_cancellable(kind, directory, input, &Cancellation::local())
}

pub(crate) fn probe_cancellable(
    kind: &str,
    directory: &Path,
    input: &Path,
    cancel: &Cancellation,
) -> Result<bool, String> {
    if !directory.is_dir() {
        return Err("The test directory is unavailable.".into());
    }
    let path = |name: &str| directory.join(name);
    let string = |p: PathBuf| p.to_string_lossy().into_owned();
    let input = input.to_string_lossy();
    let video = string(path("CompatibilityTest_Video.mp4"));
    let mut cleanup = Vec::new();
    let passed = match kind {
        "apng" => {
            let one = path("frame001.png");
            let two = path("frame002.png");
            let output = path("CompatibilityTest_APNG.png");
            let extracted = path("1.png");
            cleanup.extend([
                one.clone(),
                two.clone(),
                output.clone(),
                extracted.clone(),
                path("2.png"),
            ]);
            for p in &cleanup {
                remove(p)?;
            }
            png(&one, 255)?;
            png(&two, 0)?;
            let out = string(output);
            let first = string(one);
            success(&run(
                cancel,
                "apngasm",
                &[&out, &first, "-l1"],
                directory,
                30000,
            )) && success(&run(cancel, "apngdis", &[&out], directory, 30000))
                && nonempty(&extracted)
        }
        "ffmpeg" => {
            remove(Path::new(&video))?;
            success(&run(
                cancel,
                "ffmpeg",
                &[
                    "-hide_banner",
                    "-loglevel",
                    "error",
                    "-y",
                    "-f",
                    "lavfi",
                    "-i",
                    "testsrc=size=16x16:rate=1",
                    "-t",
                    "0.1",
                    "-pix_fmt",
                    "yuv420p",
                    &video,
                ],
                directory,
                30000,
            )) && nonempty(Path::new(&video))
        }
        "ffprobe" => {
            cleanup.push(PathBuf::from(&video));
            let result = run(
                cancel,
                "ffprobe",
                &[
                    "-v",
                    "error",
                    "-show_entries",
                    "format=duration",
                    "-of",
                    "default=noprint_wrappers=1:nokey=1",
                    &video,
                ],
                directory,
                120000,
            );
            success(&result) && !result.stdout.trim().is_empty()
        }
        "imagemagick" => {
            let output = path("convert_res.bmp");
            remove(&output)?;
            cleanup.push(output.clone());
            let out = string(output.clone());
            success(&run(cancel, "convert", &[&input, &out], directory, 30000)) && nonempty(&output)
        }
        "gifsicle" => {
            let source = path("CompatibilityTest_GIF.gif");
            let output = path("CompatibilityTest_GIF_RES.gif");
            remove(&output)?;
            cleanup.extend([source.clone(), output.clone()]);
            fs::write(
                &source,
                [
                    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 1, 0, 1, 0, 0x80, 0, 0, 0xff, 0xff, 0xff,
                    0, 0, 0, 0x21, 0xf9, 4, 1, 0, 0, 0, 0, 0x2c, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2,
                    0x44, 1, 0, 0x3b,
                ],
            )
            .map_err(|e| e.to_string())?;
            let source = string(source);
            let out = string(output.clone());
            success(&run(
                cancel,
                "gifsicle",
                &["-O3", "-i", &source, "-o", &out],
                directory,
                30000,
            )) && nonempty(&output)
        }
        "sox" => {
            let source = path("CompatibilityTest_Sound.wav");
            let output = path("TestTemp_DenoiseProfile.dp");
            remove(&source)?;
            remove(&output)?;
            cleanup.extend([source.clone(), output.clone()]);
            let source = string(source);
            let out = string(output.clone());
            success(&run(
                cancel,
                "sox",
                &["-n", &source, "synth", "0.1", "sine", "440"],
                directory,
                30000,
            )) && success(&run(
                cancel,
                "sox",
                &[&source, "-n", "noiseprof", &out],
                directory,
                30000,
            )) && nonempty(&output)
        }
        _ => return Err("Unknown utility check.".into()),
    };
    for p in cleanup {
        remove(&p)?;
    }
    Ok(passed)
}
