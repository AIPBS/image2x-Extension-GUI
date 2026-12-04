//! Component inventory and transactional installation orchestration.

use std::io::{self, BufRead, BufReader, Write};
use std::path::Path;
use std::process::Stdio;
use std::sync::{Arc, Mutex, OnceLock};

use serde::Serialize;

use crate::installer_support::{InstallLock, Workspace};

#[derive(Serialize)]
pub struct Inventory {
    pub missing_distributable: bool,
    pub missing_proprietary: bool,
}

#[derive(Default, Serialize)]
pub struct InstallStatus {
    pub job_id: String,
    pub lines: Vec<String>,
    pub phase: String,
    pub done: usize,
    pub total: usize,
    pub finished: bool,
    pub success: bool,
    pub error: String,
    pub status_text: String,
    pub poll_after_ms: u64,
    pub status_timeout_ms: u64,
}

static ACTIVE: OnceLock<Mutex<Option<Arc<Mutex<InstallStatus>>>>> = OnceLock::new();

fn active() -> &'static Mutex<Option<Arc<Mutex<InstallStatus>>>> {
    ACTIVE.get_or_init(|| Mutex::new(None))
}

// Read bounded chunks rather than trusting a child to terminate its lines.
fn read_output(stream: Box<dyn std::io::Read + Send>, state: &Mutex<InstallStatus>) {
    let mut reader = BufReader::new(stream);
    let mut line = Vec::with_capacity(4096);
    loop {
        let buffer = match reader.fill_buf() {
            Ok(buffer) => buffer,
            Err(error) => {
                push_line(state, format!("installer output error: {error}"));
                break;
            }
        };
        if buffer.is_empty() {
            break;
        }
        let count = buffer
            .iter()
            .position(|byte| *byte == b'\n' || *byte == b'\r')
            .map_or(buffer.len(), |index| index + 1)
            .min(4096 - line.len());
        line.extend_from_slice(&buffer[..count]);
        reader.consume(count);
        if line.len() == 4096
            || line
                .last()
                .is_some_and(|byte| *byte == b'\n' || *byte == b'\r')
        {
            push_line(
                state,
                String::from_utf8_lossy(&line)
                    .trim_end_matches(['\r', '\n'])
                    .to_owned(),
            );
            line.clear();
        }
    }
    if !line.is_empty() {
        push_line(state, String::from_utf8_lossy(&line).into_owned());
    }
}

fn push_line(state: &Mutex<InstallStatus>, line: String) {
    if let Ok(mut state) = state.lock() {
        let parts: Vec<_> = line.split_whitespace().collect();
        if let ["IMAGE2X_PHASE", phase, ..] = parts.as_slice() {
            state.phase = (*phase).to_owned();
            return;
        }
        if let ["IMAGE2X_PROGRESS", done, total, ..] = parts.as_slice() {
            if let (Ok(done), Ok(total)) = (done.parse(), total.parse()) {
                state.done = done;
                state.total = total;
                return;
            }
        }
        if state.lines.len() >= 1024 {
            state.lines.remove(0);
        }
        state.lines.push(line);
    }
}

/// Start one supervised installer. Its worker owns and reaps the child; the
/// child owns destination locks until its transaction and descendants finish.
pub fn start(
    application: &Path,
    runtime: &Path,
    models: &Path,
    mode: &str,
    job_id: &str,
) -> io::Result<()> {
    if !matches!(mode, "distributable" | "non-free" | "all") {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid component mode",
        ));
    }
    let mut slot = active()
        .lock()
        .map_err(|_| io::Error::other("installer registry poisoned"))?;
    if let Some(previous) = slot.as_ref() {
        let finished = previous
            .lock()
            .map_err(|_| io::Error::other("installer state poisoned"))?
            .finished;
        if !finished {
            return Err(io::Error::new(
                io::ErrorKind::AlreadyExists,
                "component installation already active",
            ));
        }
    }
    let executable = std::env::current_exe()?;
    let args = [
        std::ffi::OsStr::new("--install-components"),
        std::ffi::OsStr::new(mode),
        std::ffi::OsStr::new("--application-directory"),
        application.as_os_str(),
        std::ffi::OsStr::new("--runtime-directory"),
        runtime.as_os_str(),
        std::ffi::OsStr::new("--model-directory"),
        models.as_os_str(),
    ];
    let mut command = crate::installer_support::command(
        executable
            .to_str()
            .ok_or_else(|| io::Error::other("invalid executable path"))?,
        &args,
    );
    command.stdout(Stdio::piped()).stderr(Stdio::piped());
    let state = Arc::new(Mutex::new(InstallStatus {
        job_id: job_id.to_owned(),
        ..InstallStatus::default()
    }));
    let worker = Arc::clone(&state);
    let (started_tx, started_rx) = std::sync::mpsc::sync_channel(1);
    std::thread::Builder::new().spawn(move || {
        let mut child = match command.spawn() {
            Ok(child) => child,
            Err(error) => {
                let _ = started_tx.send(Err(error));
                return;
            }
        };
        let (done_tx, done_rx) = std::sync::mpsc::channel();
        let readers = child
            .stdout
            .take()
            .map(|s| Box::new(s) as Box<dyn std::io::Read + Send>)
            .zip(
                child
                    .stderr
                    .take()
                    .map(|s| Box::new(s) as Box<dyn std::io::Read + Send>),
            );
        let started = match readers {
            Some((stdout, stderr)) => [stdout, stderr].into_iter().try_for_each(|stream| {
                let state = Arc::clone(&worker);
                let done = done_tx.clone();
                std::thread::Builder::new()
                    .spawn(move || {
                        read_output(stream, &state);
                        let _ = done.send(());
                    })
                    .map(|_| ())
            }),
            None => Err(io::Error::other("missing installer output pipe")),
        };
        if let Err(error) = started {
            // A partially started child must not outlive a failed supervisor setup.
            let kill = child.kill();
            let wait = child.wait();
            let _ = started_tx.send(Err(io::Error::other(format!(
                "installer output setup failed: {error}; kill: {kill:?}; wait: {wait:?}"
            ))));
            return;
        }
        if started_tx.send(Ok(())).is_err() {
            let _ = child.kill();
            let _ = child.wait();
            return;
        }
        let result = child.wait();
        // Readers normally drain at exit. A descendant can retain a pipe, so
        // never hold completion hostage to EOF from an unrelated process.
        let deadline = std::time::Instant::now() + std::time::Duration::from_millis(250);
        for _ in 0..2 {
            if done_rx
                .recv_timeout(deadline.saturating_duration_since(std::time::Instant::now()))
                .is_err()
            {
                break;
            }
        }
        if let Ok(mut state) = worker.lock() {
            state.finished = true;
            match result {
                Ok(status) => {
                    state.success = status.success();
                    if !status.success() {
                        state.error = format!("component installer exited: {status}");
                    }
                }
                Err(error) => state.error = format!("component installer wait failed: {error}"),
            }
        }
    })?;
    started_rx
        .recv()
        .map_err(|_| io::Error::other("installer supervisor stopped during startup"))??;
    *slot = Some(state);
    Ok(())
}

/// Drain output while retaining completion until a new installation starts.
pub fn poll(job_id: &str) -> io::Result<InstallStatus> {
    let slot = active()
        .lock()
        .map_err(|_| io::Error::other("installer registry poisoned"))?;
    let state = slot
        .as_ref()
        .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "no component installation"))?;
    let result = {
        let mut state = state
            .lock()
            .map_err(|_| io::Error::other("installer state poisoned"))?;
        if state.job_id != job_id {
            return Err(io::Error::new(
                io::ErrorKind::NotFound,
                "component installation was not started",
            ));
        }
        InstallStatus {
            job_id: state.job_id.clone(),
            lines: std::mem::take(&mut state.lines),
            phase: state.phase.clone(),
            done: state.done,
            total: state.total,
            finished: state.finished,
            success: state.success,
            error: state.error.clone(),
            status_text: match state.phase.as_str() {
                "non-free" => "Downloading proprietary W2xEX models...",
                "distributable" => "Downloading distributable engines and public models...",
                _ => "",
            }
            .to_owned(),
            poll_after_ms: 250,
            status_timeout_ms: 30000,
        }
    };
    Ok(result)
}

pub fn inventory(runtime: &Path, models: &Path) -> Inventory {
    let still = crate::runtime::runtime_records_from_root(runtime)
        .into_iter()
        .filter(|record| {
            !matches!(
                record.engine,
                "rife-ncnn-vulkan" | "ifrnet-ncnn-vulkan" | "cain-ncnn-vulkan" | "dain-ncnn-vulkan"
            )
        })
        .any(|record| !record.available);
    let frames = [
        "rife-ncnn-vulkan",
        "ifrnet-ncnn-vulkan",
        "cain-ncnn-vulkan",
        "dain-ncnn-vulkan",
    ]
    .into_iter()
    .any(|name| {
        let executable = runtime.join(name).join(name);
        !runtime.join(name).is_dir()
            || !executable.is_file()
            || !crate::runtime::is_executable(&executable)
    });
    let missing_proprietary = crate::manifest::PROPRIETARY_MODELS.iter().any(|model| {
        ["bin", "param"].into_iter().any(|ext| {
            !models
                .join("realesrgan-ncnn-vulkan/models")
                .join(format!("{model}.{ext}"))
                .is_file()
        })
    });
    Inventory {
        missing_distributable: still || frames,
        missing_proprietary,
    }
}

/// Hold the destination lock through staging, publication, and child reaping.
pub fn install(application: &Path, runtime: &Path, models: &Path, mode: &str) -> io::Result<()> {
    if !application.is_dir() {
        return Err(io::Error::new(
            io::ErrorKind::NotFound,
            "application directory does not exist",
        ));
    }
    let (public, nonfree, maximum) = match mode {
        "distributable" => (true, false, 10),
        "non-free" => (false, true, 1),
        "all" => (true, true, 11),
        _ => {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid component mode",
            ))
        }
    };
    let _runtime_lock = if public {
        Some(InstallLock::acquire(runtime)?)
    } else {
        None
    };
    if nonfree {
        std::fs::create_dir_all(models)?;
    }
    let shared_root =
        public && nonfree && std::fs::canonicalize(runtime)? == std::fs::canonicalize(models)?;
    let _model_lock = if nonfree && !shared_root {
        Some(InstallLock::acquire(models)?)
    } else {
        None
    };
    let progress = |done: usize| -> io::Result<()> {
        writeln!(io::stdout(), "IMAGE2X_PROGRESS {done} {maximum}")?;
        io::stdout().flush()
    };
    if public {
        writeln!(io::stdout(), "IMAGE2X_PHASE distributable")?;
        progress(0)?;
        let work = Workspace::new(runtime)?;
        crate::install_public::install(runtime, &work, progress)?;
    }
    if nonfree {
        writeln!(io::stdout(), "IMAGE2X_PHASE non-free")?;
        progress(if public { 10 } else { 0 })?;
        crate::install_nonfree::install(models)?;
        progress(maximum)?;
    }
    Ok(())
}
