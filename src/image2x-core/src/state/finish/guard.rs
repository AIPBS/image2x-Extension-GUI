//! Parent-lifetime guard for one supervised desktop power command.

use std::io::{self, Read, Write};
use std::path::Path;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::ipc::cancel::frames::Cancellation;

static CLEANUP_UNCONFIRMED: AtomicBool = AtomicBool::new(false);

pub(crate) fn mark_cleanup_unconfirmed() {
    CLEANUP_UNCONFIRMED.store(true, Ordering::Release);
}

pub(crate) fn cleanup_is_unconfirmed() -> bool {
    CLEANUP_UNCONFIRMED.load(Ordering::Acquire)
}

struct ConfirmationGuard<'a>(&'a AtomicBool);

impl Drop for ConfirmationGuard<'_> {
    fn drop(&mut self) {
        if !self.0.load(Ordering::Acquire) {
            mark_cleanup_unconfirmed();
        }
    }
}

/// Execute as a separate process: EOF on stdin means the backend has gone away.
pub fn serve(action: u8, application: &Path) -> io::Result<()> {
    let mut gate = match crate::state::finish::gate::Gate::begin() {
        Ok(gate) => gate,
        Err(error) => {
            write_ready(0)?;
            return write_response(json!({
                "ok": false, "cleanup_confirmed": true,
                "child_started": false,
                "message": format!("finish action gate unavailable: {error}")
            }));
        }
    };
    // The backend cannot authorize a child until this guard owns the gate.
    if let Err(error) = write_ready(1) {
        gate.confirm()?;
        return Err(error);
    }
    let mut input = io::stdin();
    let mut start = [0u8; 1];
    if let Err(error) = input.read_exact(&mut start) {
        gate.confirm()?;
        return Err(error);
    }
    if start[0] != 1 {
        gate.confirm()?;
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "invalid finish guard handshake",
        ));
    }
    let flag = Arc::new(AtomicBool::new(false));
    let watch = Arc::clone(&flag);
    // The inherited pipe is held open by the backend for the whole operation.
    // EOF means its owner died or requested cancellation, so the supervisor
    // must terminate and reap the power child even without a live client.
    if let Err(error) = std::thread::Builder::new().spawn(move || {
        let mut bytes = [0u8; 64];
        loop {
            match input.read(&mut bytes) {
                Ok(0) | Err(_) => break,
                Ok(_) => {}
            }
        }
        watch.store(true, Ordering::Release);
    }) {
        let cleanup = gate.confirm();
        let message = match &cleanup {
            Ok(()) => format!("unable to watch finish cancellation: {error}"),
            Err(failure) => {
                format!("unable to watch finish cancellation: {error}; cleanup gate: {failure}")
            }
        };
        return write_response(json!({
            "ok": false,
            "cleanup_confirmed": cleanup.is_ok(),
            "child_started": false,
            "message": message
        }));
    }
    let cancel = Cancellation::shared(flag);
    if let Err(error) = gate.authorize() {
        let cleanup = gate.confirm();
        return write_response(json!({
            "ok": false,
            "cleanup_confirmed": cleanup.is_ok(),
            "child_started": false,
            "message": format!("unable to authorize finish action: {error}")
        }));
    }
    let (mut result, mut cleanup_confirmed, child_started) =
        match crate::state::finish::action::power_command(action, application) {
            Ok((program, args)) => {
                // The child leads its own process group (or Windows job); the guard
                // retains that ownership until the child is reaped and pipes drained.
                let (result, cleanup_confirmed) =
                    crate::engines::frame::pass::process::run_confirming_tree(
                        &program,
                        &args,
                        application,
                        Instant::now() + Duration::from_secs(30),
                        &cancel,
                        &mut gate,
                    );
                let outcome = if result.started
                    && result.finished
                    && result.exit_code == Some(0)
                    && result.diagnostic.is_empty()
                    && !cancel.is_cancelled()
                {
                    Ok(())
                } else {
                    Err(format!(
                        "finish action failed: {} {}",
                        result.diagnostic, result.stderr
                    ))
                };
                (outcome, cleanup_confirmed, result.started)
            }
            Err(error) => (Err(error), true, false),
        };
    if cleanup_confirmed {
        if let Err(error) = gate.confirm() {
            cleanup_confirmed = false;
            result = Err(format!(
                "finish cleanup gate could not be confirmed: {error}"
            ));
        }
    }
    let response = match result {
        Ok(()) => {
            json!({"ok":true, "cleanup_confirmed":cleanup_confirmed, "child_started":child_started})
        }
        Err(message) => {
            json!({"ok":false, "message":message, "cleanup_confirmed":cleanup_confirmed, "child_started":child_started})
        }
    };
    write_response(response)
}

fn write_ready(ready: u8) -> io::Result<()> {
    let stdout = io::stdout();
    let mut output = stdout.lock();
    output.write_all(&[ready])?;
    output.flush()
}

fn write_response(response: Value) -> io::Result<()> {
    let stdout = io::stdout();
    let mut output = stdout.lock();
    serde_json::to_writer(&mut output, &response)?;
    writeln!(output)?;
    output.flush()
}

pub(crate) fn run(
    action: u8,
    application: &Path,
    cancel: &Cancellation,
    cleanup_confirmed: &AtomicBool,
    dispatch_may_have_started: &AtomicBool,
) -> Result<Value, String> {
    let _confirmation = ConfirmationGuard(cleanup_confirmed);
    if cancel.is_cancelled() {
        return Err("finish action cancelled".into());
    }
    let executable = std::env::current_exe().map_err(|e| format!("finish guard: {e}"))?;
    let mut command = Command::new(executable);
    command
        .arg("--finish-guard")
        .arg(action.to_string())
        .arg("--application-directory")
        .arg(application)
        .arg("--finish-gate")
        .arg(crate::state::finish::gate::path().map_err(|error| error.to_string())?)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::inherit());
    use std::os::unix::process::CommandExt;
    // Keep the guard outside the application's process group so a
    // session shutdown cannot kill it before its child is reaped.
    command.process_group(0);
    let mut child = command
        .spawn()
        .map_err(|e| format!("cannot start finish guard: {e}"))?;
    let mut input = child.stdin.take();
    let output = match child.stdout.take() {
        Some(output) if input.is_some() => output,
        _ => {
            drop(input.take());
            wait_guard(&mut child)?;
            return Err("finish guard pipes are unavailable".into());
        }
    };
    // Drain concurrently: a guard reporting a large diagnostic must not block
    // while the backend waits for it to exit. Keep only bounded output.
    let (ready_tx, ready_rx) = std::sync::mpsc::sync_channel(1);
    let reader = match std::thread::Builder::new().spawn(move || -> io::Result<Vec<u8>> {
        let mut output = output;
        let mut ready = [0u8; 1];
        output.read_exact(&mut ready)?;
        let _ = ready_tx.send(ready[0]);
        let mut saved = Vec::new();
        let mut bytes = [0u8; 8192];
        loop {
            let n = output.read(&mut bytes)?;
            if n == 0 {
                break;
            }
            let keep = (2 * 1024 * 1024usize).saturating_sub(saved.len());
            saved.extend_from_slice(&bytes[..n.min(keep)]);
        }
        Ok(saved)
    }) {
        Ok(reader) => reader,
        Err(error) => {
            drop(input.take());
            wait_guard(&mut child)?;
            return Err(format!("cannot read finish guard output: {error}"));
        }
    };
    let ready = match ready_rx.recv_timeout(Duration::from_secs(5)) {
        Ok(value) if value <= 1 => value,
        _ => {
            drop(input.take());
            wait_guard(&mut child)?;
            let _ = reader.join();
            return Err("finish guard readiness was not confirmed".into());
        }
    };
    if ready == 1 && !cancel.is_cancelled() {
        if let Some(pipe) = input.as_mut() {
            // Once permission to start is sent, only the guard can confirm
            // that any resulting power child has been reaped.
            cleanup_confirmed.store(false, Ordering::Release);
            dispatch_may_have_started.store(true, Ordering::Release);
            if let Err(error) = pipe.write_all(&[1]) {
                drop(input.take());
                wait_guard(&mut child)?;
                let _ = reader.join();
                return Err(format!("finish guard handshake failed: {error}"));
            }
        }
    } else {
        drop(input.take());
    }
    let deadline = Instant::now() + Duration::from_secs(35);
    let cleanup_deadline = deadline + Duration::from_secs(5);
    let mut timed_out = false;
    // Never kill the guard itself: it owns the child group and must finish
    // reaping it. Closing its stdin requests cancellation and also happens
    // automatically if the backend process dies.
    let status = loop {
        if cancel.is_cancelled() || Instant::now() >= deadline {
            timed_out |= !cancel.is_cancelled();
            drop(input.take());
        }
        if Instant::now() >= cleanup_deadline {
            // The guard remains alive and owns its child; dropping the handle
            // must never be mistaken for confirmed process-tree cleanup.
            return Err("finish guard cleanup was not confirmed".into());
        }
        match child.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) => std::thread::sleep(Duration::from_millis(20)),
            Err(error) => {
                drop(input.take());
                wait_guard(&mut child)?;
                let _ = reader.join();
                return Err(format!("finish guard wait failed: {error}"));
            }
        }
    };
    drop(input);
    let output = reader
        .join()
        .map_err(|_| "finish guard reader failed")?
        .map_err(|e| format!("finish guard output: {e}"))?;
    if !status.success() {
        return Err(format!("finish guard exited: {status}"));
    }
    let response: Value = serde_json::from_slice(&output)
        .map_err(|e| format!("invalid finish guard response: {e}"))?;
    if !response.is_object()
        || !response["ok"].is_boolean()
        || !response["cleanup_confirmed"].is_boolean()
        || !response["child_started"].is_boolean()
        || (response["ok"] == false && !response["message"].is_string())
    {
        return Err("invalid finish guard response".into());
    }
    if response["cleanup_confirmed"] == true {
        cleanup_confirmed.store(true, Ordering::Release);
        if response["child_started"] == false {
            dispatch_may_have_started.store(false, Ordering::Release);
        }
    }
    if !cleanup_confirmed.load(Ordering::Acquire) {
        return Err("finish child cleanup was not confirmed".into());
    }
    if cancel.is_cancelled() {
        return Err("finish action cancelled".into());
    }
    if timed_out {
        return Err("finish action timed out".into());
    }
    if response["ok"] == true {
        Ok(json!({}))
    } else {
        Err(response["message"]
            .as_str()
            .unwrap_or("finish guard failed")
            .to_owned())
    }
}

// If the OS cannot confirm reaping, retain ownership instead of falsely
// acknowledging cancellation. Backend termination closes the guard pipe.
fn wait_guard(child: &mut std::process::Child) -> Result<(), String> {
    let deadline = Instant::now() + Duration::from_secs(5);
    loop {
        match child.try_wait() {
            Ok(Some(_)) => return Ok(()),
            Ok(None) if Instant::now() < deadline => std::thread::sleep(Duration::from_millis(20)),
            Ok(None) => return Err("finish guard cleanup was not confirmed".into()),
            Err(error) => return Err(format!("finish guard wait failed: {error}")),
        }
    }
}
