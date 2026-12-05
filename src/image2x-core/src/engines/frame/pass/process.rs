//! Bounded frame/probe supervision with continuously drained output pipes.

use std::io::{self, Read};
use std::path::Path;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

use crate::ipc::cancel::frames::Cancellation;
use crate::runtime::process::ProcessResult;

fn nonblocking(pipe: &impl std::os::fd::AsRawFd) -> io::Result<()> {
    extern "C" {
        fn fcntl(fd: i32, command: i32, ...) -> i32;
    }
    const NONBLOCK: i32 = 0x800;
    // Reader threads must not wait forever if a helper escapes the process
    // group while retaining a pipe writer. O_NONBLOCK makes an empty pipe
    // return WouldBlock, so the reader can enforce its own deadline. Existing
    // descriptor flags are retained; the child owns the separate write end.
    // SAFETY: pipe owns a live descriptor; F_GETFL/F_SETFL use integer arguments.
    let flags = unsafe { fcntl(pipe.as_raw_fd(), 3) };
    if flags < 0 || unsafe { fcntl(pipe.as_raw_fd(), 4, flags | NONBLOCK) } < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

pub(crate) fn failure(message: impl Into<String>) -> ProcessResult {
    ProcessResult {
        started: false,
        finished: false,
        exit_code: None,
        timed_out: false,
        output_valid: false,
        stdout: String::new(),
        stderr: String::new(),
        diagnostic: message.into(),
    }
}

// A reader thread drains each kernel pipe while the engine runs. Keeping only
// the first MiB bounds memory, but continuing to read prevents a full pipe from
// blocking a verbose engine. The failure marker is detected even after the cap.
fn drain(
    mut pipe: impl Read,
    deadline: Instant,
    stopped: &AtomicBool,
) -> io::Result<(String, bool)> {
    let mut captured = Vec::new();
    let mut buffer = [0; 8192];
    let mut tail = String::new();
    let mut failed = false;
    let mut cleanup_deadline = None;
    loop {
        // When Stop kills the process group, pipe joins must use the short
        // cleanup allowance, not wait out the original (possibly hours) budget.
        if stopped.load(Ordering::Acquire) && cleanup_deadline.is_none() {
            cleanup_deadline = Instant::now().checked_add(Duration::from_millis(200));
        }
        if Instant::now() >= cleanup_deadline.map_or(deadline, |cleanup| deadline.min(cleanup)) {
            return Err(io::Error::new(
                io::ErrorKind::TimedOut,
                "pipe drain deadline exceeded",
            ));
        }
        let count = match pipe.read(&mut buffer) {
            Ok(count) => count,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) if error.kind() == io::ErrorKind::WouldBlock => {
                thread::sleep(Duration::from_millis(10));
                continue;
            }
            Err(error) => return Err(error),
        };
        if count == 0 {
            break;
        }
        let text = String::from_utf8_lossy(&buffer[..count]).to_ascii_lowercase();
        failed |= format!("{tail}{text}").contains("failed");
        tail = text
            .chars()
            .rev()
            .take(5)
            .collect::<String>()
            .chars()
            .rev()
            .collect();
        let remaining = (1024 * 1024_usize).saturating_sub(captured.len());
        captured.extend_from_slice(&buffer[..count.min(remaining)]);
    }
    Ok((String::from_utf8_lossy(&captured).into_owned(), failed))
}

use crate::platform::finish::unix::{cleanup_group, kill_group};

pub(crate) fn run(
    program: &Path,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
) -> ProcessResult {
    run_with_environment(program, args, cwd, deadline, cancellation, &[])
}

pub(crate) fn run_confirming_tree(
    program: &Path,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
    gate: &mut crate::state::finish::gate::Gate,
) -> (ProcessResult, bool) {
    let mut confirmed = false;
    let result = run_inner(
        Invocation {
            program,
            args,
            cwd,
            deadline,
            cancellation,
        },
        &[],
        Some((&mut confirmed, gate)),
        true,
        true,
    );
    (result, confirmed)
}

pub(crate) fn run_generic(
    program: &Path,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
    contain_tree: bool,
) -> ProcessResult {
    run_inner(
        Invocation {
            program,
            args,
            cwd,
            deadline,
            cancellation,
        },
        &[],
        None,
        false,
        contain_tree,
    )
}

mod image_conversion;
pub(crate) use image_conversion::run_image_conversion;

pub(crate) fn run_with_environment(
    program: &Path,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
    environment: &[(String, String)],
) -> ProcessResult {
    run_inner(
        Invocation {
            program,
            args,
            cwd,
            deadline,
            cancellation,
        },
        environment,
        None,
        true,
        false,
    )
}

struct Invocation<'a> {
    program: &'a Path,
    args: &'a [String],
    cwd: &'a Path,
    deadline: Instant,
    cancellation: &'a Cancellation,
}

fn run_inner(
    invocation: Invocation<'_>,
    environment: &[(String, String)],
    mut cleanup: Option<(&mut bool, &mut crate::state::finish::gate::Gate)>,
    fail_on_marker: bool,
    contain_tree: bool,
) -> ProcessResult {
    let Invocation {
        program,
        args,
        cwd,
        deadline,
        cancellation,
    } = invocation;
    let check_tree = cleanup.is_some() || contain_tree;
    if cancellation.is_cancelled() {
        if let Some((confirmed, _)) = cleanup.as_mut() {
            **confirmed = true;
        }
        return failure("process cancelled before start");
    }
    let mut command = Command::new(program);
    command
        .args(args)
        .current_dir(cwd)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    command.envs(environment.iter().map(|(name, value)| (name, value)));
    use std::os::unix::process::CommandExt;
    command.process_group(0);
    if check_tree {
        // The inherited filter prevents descendants escaping the group whose
        // cleanup gates image-output deletion and guarded finish actions.
        // SAFETY: this hook only installs a kernel filter and returns its
        // error; it does not access parent-owned shared state.
        unsafe { command.pre_exec(crate::platform::finish::seccomp::contain) };
    }
    let spawned = command.spawn();
    let mut child = match spawned {
        Ok(child) => child,
        Err(error) => {
            if let Some((confirmed, _)) = cleanup.as_mut() {
                **confirmed = true;
            }
            return failure(error.to_string());
        }
    };
    if let Some((confirmed, gate)) = cleanup.as_mut() {
        if let Err(error) = gate.record_group(child.id()) {
            let (status, group_confirmed) =
                crate::platform::finish::unix::stop_failed_start(&mut child, true);
            **confirmed = group_confirmed;
            let mut result = failure(format!("unable to record finish process group: {error}"));
            result.started = true;
            result.finished = status.is_ok() && group_confirmed;
            result.exit_code = status.ok().and_then(|value| value.code());
            return result;
        }
    }
    // The small cleanup allowance lets killed pipe writers close before the
    // readers stop. It is not another engine attempt or an unbounded pipe join.
    let pipe_deadline = deadline
        .checked_add(Duration::from_millis(200))
        .unwrap_or(deadline);
    let stopped = Arc::new(AtomicBool::new(false));
    let stdout_stopped = Arc::clone(&stopped);
    let stderr_stopped = Arc::clone(&stopped);
    let stdout = child.stdout.take().map(|pipe| {
        thread::Builder::new().spawn(move || {
            nonblocking(&pipe)?;
            drain(pipe, pipe_deadline, &stdout_stopped)
        })
    });
    let stderr = child.stderr.take().map(|pipe| {
        thread::Builder::new().spawn(move || {
            nonblocking(&pipe)?;
            drain(pipe, pipe_deadline, &stderr_stopped)
        })
    });
    let readers = stdout
        .transpose()
        .and_then(|stdout| stderr.transpose().map(|stderr| (stdout, stderr)));
    let (stdout, stderr) = match readers {
        Ok(readers) => readers,
        Err(error) => {
            stopped.store(true, Ordering::Release);
            // OS thread creation can fail under resource pressure. Do not leave
            // a newly started engine behind when its output cannot be drained.
            let (status, confirmed) =
                crate::platform::finish::unix::stop_failed_start(&mut child, check_tree);
            if let Some((target, _)) = cleanup {
                *target = confirmed;
            }
            let mut result = failure(format!("pipe reader startup failed: {error}"));
            result.started = true;
            // The ordinary supervisor cannot confirm group cleanup on this
            // path, so callers must retain any outputs it may still be using.
            result.finished = status.is_ok() && confirmed;
            result.exit_code = status.ok().and_then(|status| status.code());
            return result;
        }
    };
    let mut timed_out = false;
    let mut diagnostic = String::new();
    let mut signal_error = None;
    let mut observation_failed = false;
    let status = loop {
        if cancellation.is_cancelled() {
            diagnostic = "process cancelled".into();
            if let Err(error) = kill_group(child.id()) {
                signal_error = Some(error);
            }
            let _ = child.kill();
            break crate::platform::finish::unix::reap_child(&mut child, check_tree)
                .map_err(|error| {
                    diagnostic.push_str(&format!("; child cleanup failed: {error}"));
                })
                .ok();
        }
        if check_tree {
            match crate::platform::finish::unix::exited_without_reaping(child.id()) {
                Ok(true) => {
                    if let Err(error) = kill_group(child.id()) {
                        signal_error = Some(error);
                    }
                    break child
                        .wait()
                        .map_err(|error| {
                            diagnostic.push_str(&format!("; child cleanup failed: {error}"));
                        })
                        .ok();
                }
                Ok(false) if Instant::now() < deadline => {
                    thread::sleep(Duration::from_millis(20));
                    continue;
                }
                Ok(false) => {
                    timed_out = true;
                    diagnostic = "process exceeded its deadline".into();
                }
                Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
                Err(error) => {
                    observation_failed = true;
                    diagnostic = format!("process observation failed: {error}");
                    if let Err(error) = kill_group(child.id()) {
                        signal_error = Some(error);
                    }
                    let _ = child.kill();
                    break crate::platform::finish::unix::reap_child(&mut child, check_tree)
                        .map_err(|error| {
                            diagnostic.push_str(&format!("; child cleanup failed: {error}"));
                        })
                        .ok();
                }
            }
            if let Err(error) = kill_group(child.id()) {
                signal_error = Some(error);
            }
            let _ = child.kill();
            break crate::platform::finish::unix::reap_child(&mut child, check_tree)
                .map_err(|error| {
                    diagnostic.push_str(&format!("; child cleanup failed: {error}"));
                })
                .ok();
        }
        // Observe without reaping so the leader pins its group ID until the
        // group has been signalled. Reaping first risks signalling a reused ID.
        match crate::platform::finish::unix::exited_without_reaping(child.id()) {
            Ok(true) => {
                if let Err(error) = kill_group(child.id()) {
                    signal_error = Some(error);
                }
                break child
                    .wait()
                    .map_err(|error| {
                        diagnostic.push_str(&format!("; child cleanup failed: {error}"));
                    })
                    .ok();
            }
            Ok(false) if Instant::now() < deadline => thread::sleep(Duration::from_millis(20)),
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            result => {
                timed_out = matches!(result, Ok(false));
                observation_failed = !timed_out;
                diagnostic = if timed_out {
                    "process exceeded its deadline".to_owned()
                } else {
                    result
                        .err()
                        .map(|error| error.to_string())
                        .unwrap_or_default()
                };
                if let Err(error) = kill_group(child.id()) {
                    signal_error = Some(error);
                }
                let _ = child.kill();
                break child
                    .wait()
                    .map_err(|error| {
                        diagnostic.push_str(&format!("; child cleanup failed: {error}"));
                    })
                    .ok();
            }
        }
    };
    // Even a normally exiting engine may leave pipe-owning helpers behind.
    let group_cleanup = if check_tree {
        cleanup_group(child.id(), signal_error, true)
    } else {
        signal_error.map_or_else(
            || {
                crate::platform::finish::unix::wait_group_empty(
                    child.id(),
                    Instant::now() + Duration::from_secs(3),
                )
            },
            Err,
        )
    };
    if let Err(error) = &group_cleanup {
        diagnostic.push_str(&format!("; process group cleanup failed: {error}"));
    }
    if let Some((confirmed, _)) = cleanup {
        *confirmed = status.is_some() && group_cleanup.is_ok();
    }
    stopped.store(true, Ordering::Release);
    let mut reader_error = false;
    let mut join_reader =
        |reader: Option<thread::JoinHandle<io::Result<(String, bool)>>>| match reader
            .map(|reader| reader.join())
        {
            Some(Ok(Ok(output))) => output,
            Some(Ok(Err(error))) => {
                reader_error = true;
                diagnostic.push_str(&format!("; pipe read failed: {error}"));
                (String::new(), true)
            }
            _ => {
                reader_error = true;
                diagnostic.push_str("; pipe reader failed");
                (String::new(), true)
            }
        };
    let (stdout, stdout_failed) = join_reader(stdout);
    let (stderr, stderr_failed) = join_reader(stderr);
    let exit_code = status.and_then(|status| status.code());
    if diagnostic.is_empty()
        && (exit_code != Some(0) || (fail_on_marker && (stdout_failed || stderr_failed)))
    {
        diagnostic = format!("process failed (exit code {exit_code:?})");
    }
    ProcessResult {
        started: true,
        finished: status.is_some() && group_cleanup.is_ok() && !reader_error && !observation_failed,
        exit_code,
        timed_out,
        output_valid: false,
        stdout,
        stderr,
        diagnostic,
    }
}
