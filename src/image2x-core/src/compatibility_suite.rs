//! Background Linux compatibility suite and incremental snapshots.
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock};

#[derive(Default)]
struct State {
    running: bool,
    done: usize,
    total: usize,
    events: Vec<Value>,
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
    state.events.push(event);
    Ok(())
}

pub(crate) fn start(application: String, parent: String) -> Result<(), String> {
    if parent.is_empty() || application.is_empty() {
        return Err("compatibility paths must not be empty".into());
    }
    {
        let mut state = lock()?;
        if state.running {
            return Err("a compatibility suite is already running".into());
        }
        *state = State {
            running: true,
            done: 0,
            total: 0,
            events: Vec::new(),
        };
    }
    // The suite owns its worker until completion; no state lock is held during probes.
    if let Err(error) = std::thread::Builder::new()
        .name("compatibility-suite".into())
        .spawn(move || {
            let result = run(&application, &parent);
            if let Ok(mut state) = lock() {
                if let Err(error) = result {
                    state.events.push(json!({"kind":"error", "message":error}));
                }
                state.running = false;
            }
        })
    {
        lock()?.running = false;
        return Err(format!("cannot start compatibility suite: {error}"));
    }
    Ok(())
}
fn run(application: &str, parent: &str) -> Result<(), String> {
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
    let outcome = run_in(application, &directory);
    let cleanup = cleanup(&directory);
    match (outcome, cleanup) {
        (Err(a), Err(b)) => Err(format!("{a}; cleanup failed: {b}")),
        (Err(a), _) => Err(a),
        (_, Err(b)) => Err(format!("cleanup failed: {b}")),
        _ => Ok(()),
    }
}
fn run_in(application: &str, directory: &Path) -> Result<(), String> {
    crate::compatibility_plan::prepare(directory)
        .map_err(|e| format!("cannot prepare fixtures: {e}"))?;
    let probes = crate::compatibility_plan::plan(Path::new(application), directory);
    lock()?.total = probes.len() + 6;
    for mut probe in probes {
        if probe.key == "waifu"
            && !crate::runtime::runtime_records(Path::new(application))
                .iter()
                .any(|record| record.engine == "waifu2x-ncnn-vulkan" && record.available)
        {
            publish(json!({"kind":"unavailable", "name":probe.name}))?;
            continue;
        }
        lock()?
            .events
            .push(json!({"kind":"starting", "name":probe.name}));
        probe.args.extend(["-g".into(), "0".into()]);
        let result = crate::engine_probe::run_compatibility_probe(
            &probe.program,
            &probe.args,
            Path::new(&probe.cwd),
            probe.timeout_ms,
            Path::new(&probe.output_path),
        );
        publish(
            json!({"kind":"engine", "name":probe.name, "key":probe.key, "proprietary":probe.proprietary, "result":result}),
        )?;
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
        lock()?
            .events
            .push(json!({"kind":"starting", "name":utility}));
        let result = crate::utility_probe::probe(utility, directory, &input);
        let (passed, error) = match result {
            Ok(passed) => (passed, String::new()),
            Err(error) => (false, error),
        };
        publish(json!({"kind":"utility", "key":utility, "passed":passed, "diagnostic":error}))?;
    }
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
pub(crate) fn poll() -> Result<Value, String> {
    let mut state = lock()?;
    Ok(
        json!({"running":state.running, "done":state.done, "total":state.total, "events":std::mem::take(&mut state.events)}),
    )
}
