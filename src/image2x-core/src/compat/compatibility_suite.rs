//! Background Linux compatibility suite and incremental snapshots.
use crate::ipc::frame_cancel::Cancellation;
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

#[derive(Default)]
struct State {
    suite_id: String,
    running: bool,
    failed: bool,
    done: usize,
    total: usize,
    events: Vec<Value>,
    results: Vec<Value>,
    planned_models: Vec<(String, String)>,
    show_gpu_support: bool,
    cancel: Option<Arc<AtomicBool>>,
    last_poll: Option<Instant>,
}
static STATE: OnceLock<Mutex<State>> = OnceLock::new();
static NEXT: AtomicU64 = AtomicU64::new(0);
fn state() -> &'static Mutex<State> {
    STATE.get_or_init(|| Mutex::new(State::default()))
}
fn lock() -> Result<std::sync::MutexGuard<'static, State>, String> {
    state()
        .lock()
        .map_err(|_| "compatibility suite state is unavailable".into())
}
fn publish(event: Value) -> Result<(), String> {
    let mut state = lock()?;
    state.done += 1;
    state.results.push(event.clone());
    state.events.push(event);
    Ok(())
}

pub(crate) fn start(application: String, parent: String, suite_id: String) -> Result<(), String> {
    if parent.is_empty() || application.is_empty() {
        return Err("compatibility paths must not be empty".into());
    }
    let flag = Arc::new(AtomicBool::new(false));
    {
        let mut state = lock()?;
        if state.running {
            return Err("a compatibility suite is already running".into());
        }
        *state = State {
            suite_id,
            running: true,
            failed: false,
            done: 0,
            total: 0,
            events: Vec::new(),
            results: Vec::new(),
            planned_models: Vec::new(),
            show_gpu_support: false,
            cancel: Some(Arc::clone(&flag)),
            last_poll: Some(Instant::now()),
        };
    }
    // The suite owns its worker until completion; no state lock is held during probes.
    if let Err(error) = std::thread::Builder::new()
        .name("compatibility-suite".into())
        .spawn(move || {
            let watchdog_flag = Arc::clone(&flag);
            // The watchdog only holds the registry lock to inspect the lease;
            // losing the client cancels the active child rather than orphaning it.
            let watchdog = std::thread::Builder::new().spawn(move || loop {
                std::thread::sleep(Duration::from_millis(500));
                let Ok(state) = lock() else {
                    watchdog_flag.store(true, Ordering::Release);
                    break;
                };
                if !state.running
                    || !state
                        .cancel
                        .as_ref()
                        .is_some_and(|f| Arc::ptr_eq(f, &watchdog_flag))
                {
                    break;
                }
                if state
                    .last_poll
                    .is_some_and(|last| last.elapsed() > Duration::from_secs(30))
                {
                    watchdog_flag.store(true, Ordering::Release);
                    break;
                }
            });
            let result = match watchdog {
                Ok(_) => run(
                    &application,
                    &parent,
                    &Cancellation::shared(Arc::clone(&flag)),
                ),
                Err(error) => Err(format!("cannot supervise compatibility suite: {error}")),
            };
            if let Ok(mut state) = lock() {
                let result = if flag.load(Ordering::Acquire) && result.is_ok() {
                    Err("Compatibility suite cancelled.".into())
                } else {
                    result
                };
                if let Err(error) = result {
                    state.failed = true;
                    let key = if error.starts_with("Compatibility suite cancelled.") {
                        "cancelled"
                    } else {
                        "failed"
                    };
                    state
                        .events
                        .push(json!({"kind":"error", "key":key, "detail":error}));
                }
                state.running = false;
            }
        })
    {
        let mut state = lock()?;
        state.running = false;
        state.failed = true;
        return Err(format!("cannot start compatibility suite: {error}"));
    }
    Ok(())
}
fn run(application: &str, parent: &str, cancel: &Cancellation) -> Result<(), String> {
    let parent = Path::new(parent);
    std::fs::create_dir_all(parent).map_err(|e| format!("cannot create fixture parent: {e}"))?;
    let directory = loop {
        let path = parent.join(format!(
            "suite-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        match std::fs::create_dir(&path) {
            Ok(()) => break path,
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("cannot create fixture directory: {e}")),
        }
    };
    let outcome = if cfg!(target_os = "windows") {
        crate::platform::compatibility_windows::run(
            Path::new(application),
            &directory,
            cancel,
            |event| {
                match event["kind"].as_str() {
                    Some("total") => lock()?.total = event["total"].as_u64().unwrap_or(0) as usize,
                    Some("starting") => lock()?.events.push(event),
                    Some("not_tested") => {
                        let mut state = lock()?;
                        state.results.push(event.clone());
                        state.events.push(event);
                    }
                    _ => publish(event)?,
                }
                Ok(())
            },
        )
    } else if cfg!(target_os = "linux") {
        run_in(application, &directory, cancel)
    } else {
        Err("Compatibility checks are not available on this platform.".into())
    };
    if outcome
        .as_ref()
        .err()
        .is_some_and(|error| error.contains("cleanup unconfirmed"))
    {
        return Err(format!(
            "{}; compatibility workspace retained at {}",
            outcome.err().unwrap_or_default(),
            directory.display()
        ));
    }
    let cleanup = cleanup(&directory);
    match (outcome, cleanup) {
        (Err(a), Err(b)) => Err(format!("{a}; cleanup failed: {b}")),
        (Err(a), _) => Err(a),
        (_, Err(b)) => Err(format!("cleanup failed: {b}")),
        _ => Ok(()),
    }
}
fn run_in(application: &str, directory: &Path, cancel: &Cancellation) -> Result<(), String> {
    crate::compat::compatibility_plan::prepare(directory)
        .map_err(|e| format!("cannot prepare fixtures: {e}"))?;
    let probes = crate::compat::compatibility_plan::plan(Path::new(application), directory);
    {
        let mut state = lock()?;
        state.total = probes.len() + 8;
        state.planned_models = probes
            .iter()
            .filter(|probe| probe.proprietary)
            .map(|probe| (probe.key.clone(), probe.name.clone()))
            .collect();
    }
    for mut probe in probes {
        if cancel.is_cancelled() {
            return Err("Compatibility suite cancelled.".into());
        }
        if probe.key == "waifu"
            && !crate::runtime::runtime_records(Path::new(application))
                .iter()
                .any(|record| record.engine == "waifu2x-ncnn-vulkan" && record.available)
        {
            lock()?.show_gpu_support = true;
            publish(
                json!({"kind":"unavailable", "key":probe.key, "name":probe.name,
                           "gpu_passed":false, "cpu_passed":false}),
            )?;
            continue;
        }
        lock()?
            .events
            .push(json!({"kind":"starting", "name":probe.name}));
        probe.args.extend(["-g".into(), "0".into()]);
        let result = crate::compat::engine_probe::run_compatibility_probe_cancellable(
            &probe.program,
            &probe.args,
            Path::new(&probe.cwd),
            probe.timeout_ms,
            Path::new(&probe.output_path),
            cancel,
        );
        if cancel.is_cancelled() {
            return Err("Compatibility suite cancelled.".into());
        }
        if matches!(
            probe.key.as_str(),
            "waifu" | "srmd" | "realsr" | "realesrgan" | "realcugan"
        ) && !result.gpu.passed
        {
            lock()?.show_gpu_support = true;
        }
        publish(json!({"kind":"engine", "name":probe.name, "key":probe.key,
                       "proprietary":probe.proprietary,
                       "result":crate::compat::compatibility_policy::engine(&result)}))?;
    }
    for event in
        crate::compat::compatibility_classic::run(Path::new(application), directory, cancel)?
    {
        publish(event)?;
    }
    let input = directory.join("Compatibility_Test.png");
    for utility in [
        "apng",
        "ffmpeg",
        "ffprobe",
        "imagemagick",
        "gifsicle",
        "sox",
    ] {
        if cancel.is_cancelled() {
            return Err("Compatibility suite cancelled.".into());
        }
        lock()?
            .events
            .push(json!({"kind":"starting", "name":utility}));
        let result =
            crate::compat::utility_probe::probe_cancellable(utility, directory, &input, cancel);
        if cancel.is_cancelled() {
            return Err("Compatibility suite cancelled.".into());
        }
        let (passed, error) = match result {
            Ok(passed) => (passed, String::new()),
            Err(error) => (false, error),
        };
        let guidance = crate::compat::utility_probe::guidance(utility);
        let guidance_applies = !passed && error.is_empty();
        let diagnostic = if !passed && error.is_empty() {
            &guidance
        } else {
            &error
        };
        publish(
            json!({"kind":"utility", "key":utility, "passed":passed, "diagnostic":diagnostic,
                       "guidance":guidance, "guidance_applies":guidance_applies,
                       "guidance_policy":crate::compat::utility_probe::guidance_policy(utility)}),
        )?;
    }
    let mut options = crate::compat::compatibility_policy::unsupported();
    for option in &mut options {
        let key = option["key"].as_str().unwrap_or("");
        let (engine, program, args) = match key {
            "caffe_cpu" | "caffe_gpu" | "caffe_cudnn" => {
                let mode = match key {
                    "caffe_cpu" => "cpu",
                    "caffe_gpu" => "gpu",
                    _ => "cudnn",
                };
                (
                    "waifu2x-caffe",
                    "waifu2x-caffe",
                    vec![
                        "-m",
                        "noise_scale",
                        "-s",
                        "2",
                        "-n",
                        "1",
                        "-p",
                        mode,
                        "-c",
                        "32",
                        "-b",
                        "1",
                        "--model_dir",
                        "models/upconv_7_anime_style_art_rgb",
                    ],
                )
            }
            "srmd_cuda" => (
                "srmd-cuda",
                "sr-cuda",
                vec!["-s", "2", "-n", "0", "-m", "model"],
            ),
            _ => continue,
        };
        if cancel.is_cancelled() {
            return Err("Compatibility suite cancelled.".into());
        }
        let root = crate::runtime::runtime_root(Path::new(application)).join(engine);
        if engine == "srmd-cuda" && !root.join("model/sr_x2.acc").is_file() {
            option["advice"] = "SRMD CUDA model sr_x2.acc is missing.".into();
            continue;
        }
        if engine == "waifu2x-caffe" && !root.join("models/upconv_7_anime_style_art_rgb").is_dir() {
            option["advice"] = "Caffe compatibility model is missing.".into();
            continue;
        }
        let output = directory.join(format!("{key}.png"));
        let mut arguments = vec![
            "-i".to_owned(),
            input.to_string_lossy().into_owned(),
            "-o".to_owned(),
            output.to_string_lossy().into_owned(),
        ];
        arguments.extend(args.into_iter().map(str::to_owned));
        let deadline = Instant::now()
            .checked_add(Duration::from_secs(60))
            .ok_or("probe deadline overflow")?;
        let result = crate::engines::frame_process::run(
            &root.join(program),
            &arguments,
            &root,
            deadline,
            cancel,
        );
        if cancel.is_cancelled() {
            return Err("Compatibility suite cancelled.".into());
        }
        if result.started && !result.finished {
            return Err("compatibility process cleanup unconfirmed".into());
        }
        option["tested"] = result.started.into();
        let passed = result.started
            && result.finished
            && result.exit_code == Some(0)
            && !result.timed_out
            && result.diagnostic.is_empty()
            && crate::compat::engine_probe::decode_png(&output).is_ok()
            && std::fs::File::open(&output)
                .ok()
                .and_then(|file| png::Decoder::new(file).read_info().ok())
                .is_some_and(|reader| reader.info().width == 64 && reader.info().height == 64);
        option["passed"] = passed.into();
        if !passed {
            let diagnostic = format!("{} {}", result.diagnostic, result.stderr)
                .trim()
                .to_owned();
            if !diagnostic.is_empty() {
                option["advice"] = diagnostic.into();
            }
        }
    }
    let event = json!({"kind":"unsupported", "options":options});
    let mut state = lock()?;
    state.results.push(event.clone());
    state.events.push(event);
    Ok(())
}
fn cleanup(directory: &Path) -> Result<(), String> {
    // The directory was exclusively created for this run and is never shared.
    for entry in std::fs::read_dir(directory).map_err(|e| e.to_string())? {
        let path: PathBuf = entry.map_err(|e| e.to_string())?.path();
        std::fs::remove_file(&path).map_err(|e| format!("{}: {e}", path.display()))?;
    }
    std::fs::remove_dir(directory).map_err(|e| format!("{}: {e}", directory.display()))
}
pub(crate) fn poll(suite_id: &str) -> Result<Value, String> {
    let mut state = lock()?;
    if state.suite_id != suite_id {
        return Err("Compatibility suite not found.".into());
    }
    state.last_poll = Some(Instant::now());
    let (summary, details) = crate::compat::compatibility_policy::lines(&state.results);
    let (localized_summary, localized_details) =
        crate::compat::compatibility_localized::lines(&state.results);
    let recommendation =
        crate::compat::compatibility_policy::windows_recommendation(&state.results);
    let pair_policy = crate::compat::compatibility_policy::pair_policy(&state.results);
    let auto_waifu = state.results.iter().any(|event| {
        event["kind"] == "engine"
            && event["key"] == "waifu"
            && event["result"]["gpu_passed"] == true
    });
    let auto_waifu_selection = auto_waifu.then(|| json!({"image_engine":0, "waifu_version":0}));
    let final_result = if state.running {
        None
    } else {
        Some(crate::compat::compatibility_result::snapshot(
            &state.results,
            state.done,
            state.total,
            state.failed,
            &state.planned_models,
        ))
    };
    let (complete, final_results, incomplete_reason) = match final_result {
        Some(Ok(results)) => (true, Some(results), None),
        Some(Err(reason)) => {
            let (key, detail) =
                if let Some(name) = reason.strip_prefix("compatibility check not reported: ") {
                    ("missing_check", Some(name))
                } else if reason == "compatibility model results do not match the plan" {
                    ("model_mismatch", None)
                } else if state.failed {
                    ("failed", None)
                } else {
                    ("invalid_results", None)
                };
            (false, None, Some(json!({"key":key, "detail":detail})))
        }
        None => (false, None, None),
    };
    Ok(
        json!({"running":state.running, "complete":complete, "final_results":final_results,
               "incomplete_reason":incomplete_reason, "done":state.done, "total":state.total, "poll_after_ms":150,
               "show_gpu_support":state.show_gpu_support, "summary":summary, "details":details,
               "localized_summary":localized_summary, "localized_details":localized_details,
               "recommendation":recommendation, "auto_waifu":auto_waifu,
               "auto_waifu_selection":auto_waifu_selection, "pair_policy":pair_policy,
               "events":std::mem::take(&mut state.events)}),
    )
}

pub(crate) fn cancel(suite_id: &str) -> Result<(), String> {
    let state = lock()?;
    if state.suite_id != suite_id {
        return Err("Compatibility suite not found.".into());
    }
    if !state.running {
        return Err("Compatibility suite is no longer running.".into());
    }
    if let Some(flag) = &state.cancel {
        flag.store(true, Ordering::Release);
    }
    Ok(())
}
