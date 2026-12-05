//! Detect a finish request's disconnected client without consuming its stream.
use std::io;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::{self, JoinHandle};
use std::time::Duration;

pub(crate) type Observer = Arc<dyn Fn() -> io::Result<bool> + Send + Sync>;

fn cancel_disconnected(id: &str, legacy: bool) {
    let cancellation = if legacy {
        image2x_core::finish_legacy_request_disconnected(id)
    } else {
        image2x_core::finish_request_disconnected(id)
    };
    if let Err(error) = cancellation {
        eprintln!("finish cancellation on disconnect failed: {error}");
    }
}

pub(crate) struct Watch {
    stopped: Arc<AtomicBool>,
    disconnected: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl Watch {
    pub(crate) fn disconnected(&self) -> &AtomicBool {
        &self.disconnected
    }
    pub(crate) fn stop(mut self) -> io::Result<()> {
        self.stopped.store(true, Ordering::Release);
        match self.thread.take() {
            Some(thread) => thread
                .join()
                .map_err(|_| io::Error::other("finish disconnect watcher failed")),
            None => Ok(()),
        }
    }
}

impl Drop for Watch {
    fn drop(&mut self) {
        // Even an unwinding request must release its duplicated socket and
        // join the observer, otherwise that observer can retain the connection.
        self.stopped.store(true, Ordering::Release);
        if let Some(thread) = self.thread.take() {
            if thread.join().is_err() {
                eprintln!("finish disconnect watcher failed");
            }
        }
    }
}

pub(crate) fn start(line: &str, observer: Observer) -> io::Result<Option<Watch>> {
    let Ok(value) = serde_json::from_str::<serde_json::Value>(line) else {
        return Ok(None);
    };
    if value["type"] != "finish_action" {
        return Ok(None);
    }
    let legacy = match value["operation"].as_str() {
        Some("transaction_countdown" | "transaction_complete" | "transaction_advance") => false,
        Some("countdown" | "execute") => true,
        _ => return Ok(None),
    };
    let Some(id) = value[if legacy { "id" } else { "job_id" }]
        .as_str()
        .filter(|id| !id.is_empty() && id.len() <= 128)
    else {
        return Ok(None);
    };
    let id = id.to_owned();
    let stopped = Arc::new(AtomicBool::new(false));
    let flag = Arc::clone(&stopped);
    let disconnected = Arc::new(AtomicBool::new(false));
    let disconnected_flag = Arc::clone(&disconnected);
    match observer() {
        Ok(false) => {}
        result => {
            if let Err(error) = result {
                eprintln!("finish connection observation failed: {error}");
            }
            disconnected.store(true, Ordering::Release);
            cancel_disconnected(&id, legacy);
            return Ok(Some(Watch {
                stopped,
                disconnected,
                thread: None,
            }));
        }
    }
    // The watcher owns its duplicated connection handle until the request
    // completes. A disconnect cancels the registered job, including a power
    // child, without consuming bytes from the protocol reader.
    let thread = thread::Builder::new()
        .name("finish-disconnect".into())
        .spawn(move || {
            while !flag.load(Ordering::Acquire) {
                match observer() {
                    Ok(false) => thread::sleep(Duration::from_millis(100)),
                    outcome => {
                        disconnected_flag.store(true, Ordering::Release);
                        if let Err(error) = outcome {
                            eprintln!("finish connection observation failed: {error}");
                        }
                        cancel_disconnected(&id, legacy);
                        break;
                    }
                }
            }
        })?;
    Ok(Some(Watch {
        stopped,
        disconnected,
        thread: Some(thread),
    }))
}

pub(crate) fn unix_peer_closed(stream: &std::os::unix::net::UnixStream) -> io::Result<bool> {
    use std::os::fd::AsRawFd;
    type PollCount = usize;
    #[repr(C)]
    struct PollFd {
        fd: i32,
        events: i16,
        revents: i16,
    }
    unsafe extern "C" {
        fn poll(fds: *mut PollFd, count: PollCount, timeout: i32) -> i32;
        fn recv(fd: i32, buffer: *mut u8, len: usize, flags: i32) -> isize;
    }
    let mut fd = PollFd {
        fd: stream.as_raw_fd(),
        events: 1,
        revents: 0,
    };
    // SAFETY: fd is a live socket and the single pollfd is valid for this call.
    let ready = unsafe { poll(&mut fd, 1, 0) };
    if ready < 0 {
        let error = io::Error::last_os_error();
        return if error.kind() == io::ErrorKind::Interrupted {
            Ok(false)
        } else {
            Err(error)
        };
    }
    if fd.revents & (0x08 | 0x10 | 0x20) != 0 {
        return Ok(true);
    }
    if fd.revents & 1 == 0 {
        return Ok(false);
    }
    const DONTWAIT: i32 = 0x40;
    let mut byte = 0u8;
    // SAFETY: the byte buffer is valid and MSG_PEEK never consumes protocol data.
    let count = unsafe { recv(fd.fd, &mut byte, 1, 0x2 | DONTWAIT) };
    if count == 0 {
        return Ok(true);
    }
    if count > 0 {
        return Ok(false);
    }
    let error = io::Error::last_os_error();
    if matches!(
        error.kind(),
        io::ErrorKind::WouldBlock | io::ErrorKind::Interrupted
    ) {
        Ok(false)
    } else {
        Err(error)
    }
}
