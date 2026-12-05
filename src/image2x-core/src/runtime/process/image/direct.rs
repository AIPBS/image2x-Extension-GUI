//! Private staging for image commands with explicit output arguments.

use super::job::StageAllocator;
use crate::ipc::cancel::frames::Cancellation;
use crate::ipc::protocol::ImageJobStage;
use crate::runtime::process::{run_command_cancellable, ProcessResult};
use std::collections::HashMap;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT_STAGE: AtomicU64 = AtomicU64::new(0);

struct Stage {
    input: PathBuf,
    output: PathBuf,
    destination: PathBuf,
    directory: PathBuf,
    args: Vec<String>,
}

fn absolute(cwd: &Path, path: &str) -> PathBuf {
    let path = Path::new(path);
    if path.is_absolute() {
        path.to_path_buf()
    } else {
        cwd.join(path)
    }
}

fn private_directory(parent: &Path) -> Result<PathBuf, String> {
    for _ in 0..128 {
        let n = NEXT_STAGE.fetch_add(1, Ordering::Relaxed);
        let path = parent.join(format!(".image2x-stage-{}-{n}", std::process::id()));
        let mut builder = fs::DirBuilder::new();
        {
            use std::os::unix::fs::DirBuilderExt;
            builder.mode(0o700);
        }
        match builder.create(&path) {
            Ok(()) => return Ok(path),
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("cannot create image staging directory: {error}")),
        }
    }
    Err("cannot allocate image staging directory".into())
}

fn prepare(cwd: &Path, stages: &[ImageJobStage]) -> Result<Vec<Stage>, String> {
    let mut prepared: Vec<Stage> = Vec::new();
    let mut replacements: HashMap<String, String> = HashMap::new();
    for stage in stages {
        let destination = absolute(cwd, &stage.output_path);
        let result = (|| {
            match fs::symlink_metadata(&destination) {
                Ok(_) => {
                    return Err(format!(
                        "image output already exists: {}",
                        destination.display()
                    ))
                }
                Err(error) if error.kind() == io::ErrorKind::NotFound => {}
                Err(error) => return Err(format!("cannot inspect image output: {error}")),
            }
            let name = destination
                .file_name()
                .ok_or("image output filename is missing")?;
            let parent = destination
                .parent()
                .ok_or("image output directory is missing")?;
            let input = replacements
                .get(&stage.input_path)
                .map(PathBuf::from)
                .unwrap_or_else(|| absolute(cwd, &stage.input_path));
            let directory = private_directory(parent)?;
            let output = directory.join(name);
            let output_text = match output.to_str() {
                Some(value) => value.to_owned(),
                None => {
                    let _ = fs::remove_dir(&directory);
                    return Err("image staging path is not UTF-8".into());
                }
            };
            let args = stage
                .args
                .iter()
                .map(|arg| {
                    if arg == &stage.output_path {
                        output_text.clone()
                    } else {
                        replacements
                            .get(arg)
                            .cloned()
                            .unwrap_or_else(|| arg.clone())
                    }
                })
                .collect();
            replacements.insert(stage.output_path.clone(), output_text);
            Ok(Stage {
                input,
                output,
                destination,
                directory,
                args,
            })
        })();
        match result {
            Ok(stage) => prepared.push(stage),
            Err(error) => {
                if let Err(cleanup) = cleanup_staging(&prepared) {
                    return Err(format!("{error}; staging cleanup failed: {cleanup}"));
                }
                return Err(error);
            }
        }
    }
    Ok(prepared)
}

fn cleanup_staging(stages: &[Stage]) -> Result<(), String> {
    for stage in stages {
        match fs::remove_file(&stage.output) {
            Ok(()) => {}
            Err(error) if error.kind() == io::ErrorKind::NotFound => {}
            Err(error) => return Err(format!("{}: {error}", stage.output.display())),
        }
        fs::remove_dir(&stage.directory)
            .map_err(|error| format!("{}: {error}", stage.directory.display()))?;
    }
    Ok(())
}

pub(super) struct StagedJob<'a, 'b> {
    pub(super) program: &'b str,
    pub(super) cwd: &'b Path,
    pub(super) stages: &'b [ImageJobStage],
    pub(super) timeout_ms: u64,
    pub(super) retry_count: u32,
    pub(super) cancellation: &'b Cancellation,
    pub(super) complete: bool,
    pub(super) gpu_lease: Option<&'b crate::engines::still::srmd::gpu::Lease>,
    pub(super) allocator: Option<StageAllocator<'a>>,
}

pub(super) fn run_staged(job: StagedJob<'_, '_>) -> ProcessResult {
    let StagedJob {
        program,
        cwd,
        stages,
        timeout_ms,
        retry_count,
        cancellation,
        complete,
        gpu_lease,
        mut allocator,
    } = job;
    let mut last = crate::engines::frame::pass::process::failure("image job has no stages");
    let mut devices = vec![None; stages.len()];
    for _ in 0..=retry_count {
        if cancellation.is_cancelled() {
            return super::job::cancelled(last);
        }
        let prepared = match prepare(cwd, stages) {
            Ok(prepared) => prepared,
            Err(error) => return crate::engines::frame::pass::process::failure(error),
        };
        let mut completed = true;
        let mut terminal = false;
        for (index, stage) in prepared.iter().enumerate() {
            if cancellation.is_cancelled() {
                last = super::job::cancelled(last);
                completed = false;
                break;
            }
            if !stage.input.is_file() {
                last = crate::engines::frame::pass::process::failure(format!(
                    "input image is unavailable: {}",
                    stage.input.display()
                ));
                completed = false;
                break;
            }
            let mut args = stage.args.clone();
            if let Some(lease) = gpu_lease {
                if devices[index].is_none() {
                    match lease.request(index, cancellation, timeout_ms) {
                        Ok(device) => devices[index] = Some(device),
                        Err(error) => {
                            last = crate::engines::frame::pass::process::failure(error);
                            completed = false;
                            terminal = true;
                            break;
                        }
                    }
                }
                let mut retained = Vec::new();
                let mut i = 0;
                while i < args.len() {
                    if args[i] == "-g" || args[i] == "-t" {
                        i += 2;
                    } else {
                        retained.push(args[i].clone());
                        i += 1;
                    }
                }
                if let Some((gpu, tile)) = &devices[index] {
                    retained.extend(["-g".into(), gpu.clone(), "-t".into(), tile.clone()]);
                }
                args = retained;
            }
            if let Some(allocate) = allocator.as_deref_mut() {
                let current = ImageJobStage {
                    input_path: stage.input.to_string_lossy().into_owned(),
                    output_path: stage.output.to_string_lossy().into_owned(),
                    args,
                };
                match allocate(index, &current) {
                    Ok(allocated) => args = allocated,
                    Err(error) => {
                        last = crate::engines::frame::pass::process::failure(error);
                        completed = false;
                        terminal = true;
                        break;
                    }
                }
            }
            let (result, confirmed) = run_command_cancellable(
                program,
                &args,
                cwd,
                timeout_ms,
                Some(&stage.output),
                cancellation,
            );
            last = result;
            // The private outputs remain owned until the entire child tree exits.
            if !confirmed {
                last.output_valid = false;
                last.finished = false;
                last.diagnostic.push_str(&format!(
                    "; process cleanup unconfirmed; image staging retained at {}",
                    stage.directory.display()
                ));
                return last;
            }
            if cancellation.is_cancelled() {
                last = super::job::cancelled(last);
                completed = false;
                break;
            }
            if !last.succeeded() {
                completed = false;
                break;
            }
        }
        if completed {
            // Hold the cancellation lock across no-clobber publication.
            let publish = || {
                for stage in &prepared {
                    fs::symlink_metadata(&stage.output)
                        .and_then(|metadata| {
                            if !metadata.is_file() {
                                return Err(io::Error::other("staged output is not a regular file"));
                            }
                            crate::image::publication::rename::no_replace(&stage.output, &stage.destination)
                        })
                        .map_err(|error| format!("image publication failed at {}; already published outputs and staging retained: {error}", stage.destination.display()))?;
                }
                Ok(())
            };
            let published = if complete {
                cancellation.commit(publish)
            } else {
                cancellation.run_if_active(publish)
            };
            match published {
                Ok(()) => {
                    if let Err(error) = cleanup_staging(&prepared) {
                        last.diagnostic
                            .push_str(&format!("; staging cleanup failed: {error}"));
                    }
                    return last;
                }
                Err(error) => {
                    last.output_valid = false;
                    last.finished = false;
                    last.diagnostic
                        .push_str(&format!("; {error}; staging retained"));
                    return last;
                }
            }
        }
        if let Err(error) = cleanup_staging(&prepared) {
            last.diagnostic
                .push_str(&format!("; staging cleanup failed: {error}"));
            return last;
        }
        if terminal || cancellation.is_cancelled() {
            return last;
        }
    }
    last
}
