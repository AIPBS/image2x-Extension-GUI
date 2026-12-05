//! One bounded frame-engine folder pass, with clean retries and PNG checks.
//!
//! Explicit cancellation stops active passes; disconnect alone does not.

use crate::engines::frame::pass::process::{failure, run};
use crate::ipc::cancel::frames::Cancellation;
use crate::ipc::protocol::FrameJob;
use crate::runtime::process::ProcessResult;
use crate::runtime::{is_executable, runtime_root};
use serde::Serialize;
use std::collections::HashSet;
use std::fs;
use std::path::{Component, Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

/// ProcessResult wire fields plus the number of validated output frames.
#[derive(Debug, Serialize)]
pub struct FrameResult {
    #[serde(flatten)]
    pub process: ProcessResult,
    pub frame_count: u32,
}
/// Scoped failures distinguish a clean engine failure from all fatal failures.
pub(crate) enum ScopedFailure {
    Engine(FrameResult),
    Fatal(FrameResult),
}
static OUTPUTS: OnceLock<Mutex<HashSet<PathBuf>>> = OnceLock::new();
struct OutputLease(PathBuf);
impl OutputLease {
    fn acquire(path: PathBuf) -> Result<Self, String> {
        // The mutex protects only reservations, not engine execution. The lease
        // lives through all attempts and pipe joins, so another connection cannot
        // clean or overwrite this job's output while its child is still alive.
        let mut outputs = OUTPUTS
            .get_or_init(Default::default)
            .lock()
            .map_err(|_| "output reservation lock is poisoned")?;
        if outputs
            .iter()
            .any(|other| path.starts_with(other) || other.starts_with(&path))
        {
            return Err("output folder is already used by another frame job".into());
        }
        outputs.insert(path.clone());
        Ok(Self(path))
    }
}
impl Drop for OutputLease {
    fn drop(&mut self) {
        if let Some(outputs) = OUTPUTS.get() {
            if let Ok(mut outputs) = outputs.lock() {
                outputs.remove(&self.0);
            }
        }
    }
}
struct Prepared {
    executable: PathBuf,
    directory: PathBuf,
    output: PathBuf,
    args: Vec<String>,
    width: usize,
    _lease: OutputLease,
}
pub(crate) const MAX_INTERPOLATION_ATTEMPTS: u32 = 999_999_999;
fn prepare(application: &Path, job: &FrameJob, scoped: bool) -> Result<Prepared, String> {
    if !matches!(
        job.engine.as_str(),
        "ifrnet-ncnn-vulkan" | "rife-ncnn-vulkan" | "cain-ncnn-vulkan" | "dain-ncnn-vulkan"
    ) {
        return Err(format!("unsupported frame engine: {}", job.engine));
    }
    let mut components = Path::new(&job.model).components();
    if !matches!(components.next(), Some(Component::Normal(_))) || components.next().is_some() {
        return Err("model must be a directory name".into());
    }
    if job.timeout_ms == 0 || job.expected_frames == 0 || (!scoped && job.retry_count > 100) {
        return Err(
            "timeout and expected_frames must be positive; retry_count must be <= 100".into(),
        );
    }
    if scoped && job.retry_count >= MAX_INTERPOLATION_ATTEMPTS {
        return Err("interpolation retry count exceeds the UI limit".into());
    }
    let directory = fs::canonicalize(runtime_root(application).join(&job.engine))
        .map_err(|error| format!("runtime is unavailable: {error}"))?;
    let executable = directory.join(&job.engine);
    if !executable.is_file() || !is_executable(&executable) {
        return Err(format!(
            "runtime executable is unavailable: {}",
            executable.display()
        ));
    }
    let model = fs::canonicalize(directory.join(&job.model))
        .map_err(|error| format!("model is unavailable: {error}"))?;
    if !model.is_dir()
        || !model.starts_with(&directory)
        || fs::read_dir(&model)
            .map_err(|error| error.to_string())?
            .next()
            .is_none()
    {
        return Err("model directory is empty or outside the runtime".into());
    }
    validate_model_files(&job.engine, &job.model, &model)?;
    let input = fs::canonicalize(&job.input_path)
        .map_err(|error| format!("input folder is unavailable: {error}"))?;
    if !input.is_dir()
        || fs::read_dir(&input)
            .map_err(|error| error.to_string())?
            .filter_map(Result::ok)
            .all(|entry| entry.path().extension().is_none_or(|ext| ext != "png"))
    {
        return Err("input folder must contain PNG frames".into());
    }
    fs::create_dir_all(&job.output_path).map_err(|error| format!("output folder: {error}"))?;
    let output = fs::canonicalize(&job.output_path).map_err(|error| error.to_string())?;
    if output.starts_with(&input)
        || input.starts_with(&output)
        || output.starts_with(&directory)
        || directory.starts_with(&output)
    {
        return Err("output folder overlaps input or runtime".into());
    }
    let lease = OutputLease::acquire(output.clone())?;
    if fs::read_dir(&output)
        .map_err(|error| error.to_string())?
        .next()
        .is_some()
    {
        return Err("output folder must be empty before a frame job".into());
    }
    let mut args = Vec::new();
    let mut format = format!("%0{}d.png", job.expected_frames.to_string().len());
    let mut index = 0;
    while index < job.args.len() {
        let arg = &job.args[index];
        if matches!(arg.as_str(), "-i" | "-o" | "-m" | "-f") {
            let value = job
                .args
                .get(index + 1)
                .ok_or_else(|| format!("missing value for {arg}"))?;
            if arg == "-f" {
                format = value.clone();
            }
            index += 2;
        } else {
            args.push(arg.clone());
            index += 1;
        }
    }
    let width = format
        .strip_prefix("%0")
        .and_then(|value| value.strip_suffix("d.png"))
        .and_then(|value| value.parse::<usize>().ok())
        .filter(|width| (1..=20).contains(width))
        .ok_or("frame format must be %0Nd.png with N between 1 and 20")?;
    for (flag, value) in [("-i", input), ("-o", output.clone()), ("-m", model)] {
        args.extend([flag.to_owned(), value.to_string_lossy().into_owned()]);
    }
    args.extend(["-f".into(), format]);
    Ok(Prepared {
        executable,
        directory,
        output,
        args,
        width,
        _lease: lease,
    })
}
fn validate_model_files(engine: &str, name: &str, model: &Path) -> Result<(), String> {
    // Keep IFRNet's established nonempty-directory policy. RIFE v4 models use
    // only flownet; older named models also need contextnet and fusionnet.
    // CAIN and DAIN use fixed model directories and distinct NCNN networks.
    // These filesystem checks cannot prove compatibility with an installed
    // executable: unsupported NCNN layers still fail through the real process.
    let networks: &[&str] = match engine {
        "rife-ncnn-vulkan" if name.starts_with("rife-v4") => &["flownet"],
        "rife-ncnn-vulkan" => &["flownet", "contextnet", "fusionnet"],
        "cain-ncnn-vulkan" if name == "cain" => &["cain"],
        "dain-ncnn-vulkan" if name == "best" => &["ctxnet", "depthnet", "flownet", "interpolation"],
        "cain-ncnn-vulkan" | "dain-ncnn-vulkan" => {
            return Err(format!("unsupported model directory for {engine}: {name}"));
        }
        _ => &[],
    };
    for network in networks {
        for extension in ["param", "bin"] {
            let file = model.join(format!("{network}.{extension}"));
            let canonical = fs::canonicalize(&file).map_err(|error| {
                format!("model file is unavailable: {}: {error}", file.display())
            })?;
            let metadata = fs::metadata(&canonical).map_err(|error| error.to_string())?;
            if !canonical.starts_with(model) || !metadata.is_file() || metadata.len() == 0 {
                return Err(format!(
                    "model file is empty or outside model: {}",
                    file.display()
                ));
            }
        }
    }
    Ok(())
}
fn validate_output(folder: &Path, expected: u32, width: usize) -> Result<u32, (String, bool)> {
    let entries = fs::read_dir(folder)
        .map_err(|error| (error.to_string(), false))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|error| (error.to_string(), false))?;
    if entries.len() != expected as usize {
        return Err((
            format!(
                "incomplete frame output: expected {expected}, found {}",
                entries.len()
            ),
            true,
        ));
    }
    for number in 1..=expected {
        let path = folder.join(format!("{number:0width$}.png"));
        if !fs::symlink_metadata(&path)
            .map_err(|error| {
                (
                    error.to_string(),
                    error.kind() == std::io::ErrorKind::NotFound,
                )
            })?
            .file_type()
            .is_file()
        {
            return Err((
                format!("frame is not a regular file: {}", path.display()),
                true,
            ));
        }
        let file = fs::File::open(&path).map_err(|error| {
            (
                format!("cannot open frame {}: {error}", path.display()),
                error.kind() == std::io::ErrorKind::NotFound,
            )
        })?;
        let mut reader = png::Decoder::new(std::io::BufReader::new(file))
            .read_info()
            .map_err(|error| png_error(&path, error))?;
        let size = reader.output_buffer_size();
        let mut pixels = Vec::new();
        pixels.try_reserve_exact(size).map_err(|error| {
            (
                format!("cannot allocate frame buffer {}: {error}", path.display()),
                false,
            )
        })?;
        pixels.resize(size, 0);
        reader
            .next_frame(&mut pixels)
            .map_err(|error| png_error(&path, error))?;
    }
    Ok(expected)
}
fn png_error(path: &Path, error: png::DecodingError) -> (String, bool) {
    let invalid = match &error {
        png::DecodingError::IoError(error) => error.kind() == std::io::ErrorKind::UnexpectedEof,
        _ => true,
    };
    (
        format!("invalid PNG frame {}: {error}", path.display()),
        invalid,
    )
}
fn clean_output(folder: &Path) -> Result<(), String> {
    for entry in fs::read_dir(folder).map_err(|error| error.to_string())? {
        let path = entry.map_err(|error| error.to_string())?.path();
        if path.is_dir() && !path.is_symlink() {
            fs::remove_dir_all(&path).map_err(|error| error.to_string())?;
        } else {
            fs::remove_file(&path).map_err(|error| error.to_string())?;
        }
    }
    Ok(())
}
/// Execute one folder pass. retry_count is additional attempts; timeout_ms is
/// the total execution budget, shared by all attempts, not reset on retry.
pub fn run_frame_job(application: &Path, job: &FrameJob) -> FrameResult {
    run_cancellable(application, job, &mut Cancellation::local())
}
pub(crate) fn run_frame_request(application: &Path, id: &str, job: &FrameJob) -> FrameResult {
    let mut cancellation = match Cancellation::register(id) {
        Ok(token) => token,
        Err(message) => {
            return FrameResult {
                process: failure(message),
                frame_count: 0,
            }
        }
    };
    let mut result = run_cancellable(application, job, &mut cancellation);
    if cancellation.complete() {
        result.process.output_valid = false;
        if !result.process.diagnostic.contains("cancelled") {
            result.process.diagnostic =
                format!("frame job cancelled; {}", result.process.diagnostic);
        }
        result.frame_count = 0;
    }
    result
}
fn run_cancellable(
    application: &Path,
    job: &FrameJob,
    cancellation: &mut Cancellation,
) -> FrameResult {
    let Some(deadline) = Instant::now().checked_add(Duration::from_millis(job.timeout_ms)) else {
        return FrameResult {
            process: failure("timeout is too large"),
            frame_count: 0,
        };
    };
    run_attempts(application, job, deadline, cancellation, None).0
}
/// Run a pass within the enclosing video job without completing its cancellation token.
pub(crate) fn run_scoped(
    application: &Path,
    job: &FrameJob,
    deadline: Instant,
    cancellation: &Cancellation,
    auto_adjust: bool,
    reduced_threads: &AtomicBool,
) -> Result<FrameResult, ScopedFailure> {
    let (result, engine_failure) = run_attempts(
        application,
        job,
        deadline,
        cancellation,
        Some((auto_adjust, reduced_threads)),
    );
    if result.process.output_valid {
        Ok(result)
    } else if engine_failure {
        Err(ScopedFailure::Engine(result))
    } else {
        Err(ScopedFailure::Fatal(result))
    }
}
fn run_attempts(
    application: &Path,
    job: &FrameJob,
    deadline: Instant,
    cancellation: &Cancellation,
    adjustment: Option<(bool, &AtomicBool)>,
) -> (FrameResult, bool) {
    let prepared = match prepare(application, job, adjustment.is_some()) {
        Ok(prepared) => prepared,
        Err(message) => {
            return (
                FrameResult {
                    process: failure(message),
                    frame_count: 0,
                },
                false,
            )
        }
    };
    let mut result = failure("frame job did not run");
    let mut engine_failure = false;
    for attempt in 0..=job.retry_count {
        if cancellation.is_cancelled() || Instant::now() >= deadline {
            result.diagnostic = if cancellation.is_cancelled() {
                "frame job cancelled"
            } else {
                "frame job exceeded its deadline"
            }
            .into();
            engine_failure = false;
            break;
        }
        let mut args = prepared.args.clone();
        if adjustment.is_some_and(|(_, reduced)| reduced.load(Ordering::Acquire)) {
            if let Some(index) = args.iter().position(|arg| arg == "-j") {
                let Some(value) = args.get_mut(index + 1) else {
                    return (
                        FrameResult {
                            process: failure("missing value for -j"),
                            frame_count: 0,
                        },
                        false,
                    );
                };
                let Some(workers) = value.split(':').nth(1).filter(|part| !part.is_empty()) else {
                    return (
                        FrameResult {
                            process: failure("invalid frame thread settings"),
                            frame_count: 0,
                        },
                        false,
                    );
                };
                let count = workers.split(',').count();
                *value = format!("{count}:{}:{count}", vec!["1"; count].join(","));
            }
        }
        result = run(
            &prepared.executable,
            &args,
            &prepared.directory,
            deadline,
            cancellation,
        );
        engine_failure = result.started
            && result.finished
            && result.exit_code.is_some()
            && !result.timed_out
            && !result.diagnostic.is_empty()
            && !cancellation.is_cancelled();
        if adjustment.is_some() && (!result.started || !result.finished) {
            engine_failure = false;
            break;
        }
        if result.diagnostic.is_empty() && result.finished && result.exit_code == Some(0) {
            match validate_output(&prepared.output, job.expected_frames, prepared.width) {
                Ok(frame_count) => {
                    let accepted = if adjustment.is_some() {
                        !cancellation.is_cancelled() && Instant::now() < deadline
                    } else {
                        !cancellation.try_complete().unwrap_or(true)
                    };
                    if accepted {
                        result.output_valid = true;
                        return (
                            FrameResult {
                                process: result,
                                frame_count,
                            },
                            false,
                        );
                    }
                    result.timed_out = !cancellation.is_cancelled() && Instant::now() >= deadline;
                    result.diagnostic = if result.timed_out {
                        "frame job exceeded its deadline"
                    } else {
                        "frame job cancelled"
                    }
                    .into();
                }
                Err((message, invalid)) => {
                    result.diagnostic = message;
                    engine_failure = invalid;
                }
            }
        }
        if let Err(error) = clean_output(&prepared.output) {
            engine_failure = false;
            result
                .diagnostic
                .push_str(&format!("; output cleanup failed: {error}"));
            break;
        }
        if cancellation.is_cancelled() {
            engine_failure = false;
            result.diagnostic = "frame job cancelled".into();
            break;
        }
        if result.timed_out || Instant::now() >= deadline {
            engine_failure = false;
            break;
        }
        if adjustment.is_some() && !engine_failure {
            break;
        }
        if let Some((auto_adjust, reduced)) = adjustment {
            if attempt == job.retry_count {
                break;
            }
            if auto_adjust && attempt >= 2 {
                reduced.store(true, Ordering::Release);
            }
            let until = Instant::now()
                .checked_add(Duration::from_secs(5))
                .unwrap_or(deadline)
                .min(deadline);
            while Instant::now() < until && !cancellation.is_cancelled() {
                thread::sleep(
                    until
                        .saturating_duration_since(Instant::now())
                        .min(Duration::from_millis(20)),
                );
            }
            if cancellation.is_cancelled() {
                result.diagnostic = "frame job cancelled".into();
                engine_failure = false;
                break;
            }
            if Instant::now() >= deadline {
                result.timed_out = true;
                result.diagnostic = "frame job exceeded its deadline".into();
                engine_failure = false;
                break;
            }
        }
    }
    (
        FrameResult {
            process: result,
            frame_count: 0,
        },
        engine_failure,
    )
}
