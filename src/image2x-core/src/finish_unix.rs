//! Process-group signalling and reaping checks for Unix children.
use std::io;
use std::thread;
use std::time::{Duration, Instant};

unsafe extern "C" {
    fn kill(pid: i32, signal: i32) -> i32;
}

pub(crate) fn kill_group(id: u32) -> io::Result<()> {
    // Negative IDs target only the child's own process group.
    // SAFETY: kill receives integers and accesses no Rust memory.
    if unsafe { kill(-(id as i32), 9) } == 0 {
        return Ok(());
    }
    let error = io::Error::last_os_error();
    if error.raw_os_error() == Some(3) {
        Ok(())
    } else {
        Err(error)
    }
}

pub(crate) fn group_absent(id: u32) -> io::Result<bool> {
    // SAFETY: signal zero only checks existence of the specified process group.
    if unsafe { kill(-(id as i32), 0) } == 0 {
        return Ok(false);
    }
    let error = io::Error::last_os_error();
    if error.raw_os_error() == Some(3) {
        Ok(true)
    } else {
        Err(error)
    }
}

pub(crate) fn wait_group_empty(id: u32, deadline: Instant) -> io::Result<()> {
    loop {
        // Signal zero observes whether the kernel still has group members.
        // SAFETY: kill receives integers and accesses no Rust memory.
        if unsafe { kill(-(id as i32), 0) } != 0 {
            let error = io::Error::last_os_error();
            return if error.raw_os_error() == Some(3) {
                Ok(())
            } else {
                Err(error)
            };
        }
        if Instant::now() >= deadline {
            return Err(io::Error::new(
                io::ErrorKind::TimedOut,
                "process group still exists",
            ));
        }
        thread::sleep(Duration::from_millis(20));
    }
}

pub(crate) fn cleanup_group(
    id: u32,
    signal_error: Option<io::Error>,
    check_tree: bool,
) -> io::Result<()> {
    if !check_tree {
        return kill_group(id);
    }
    // The reaped leader's numeric ID must not be signalled a second time:
    // the kernel could otherwise have reassigned it to an unrelated group.
    match signal_error {
        Some(error) => Err(error),
        None => wait_group_empty(id, Instant::now() + Duration::from_secs(3)),
    }
}

pub(crate) fn wait_child(
    child: &mut std::process::Child,
    deadline: Instant,
) -> io::Result<std::process::ExitStatus> {
    loop {
        match child.try_wait()? {
            Some(status) => return Ok(status),
            None if Instant::now() < deadline => thread::sleep(Duration::from_millis(20)),
            None => {
                return Err(io::Error::new(
                    io::ErrorKind::TimedOut,
                    "child exit was not confirmed",
                ))
            }
        }
    }
}

pub(crate) fn reap_child(
    child: &mut std::process::Child,
    check_tree: bool,
) -> io::Result<std::process::ExitStatus> {
    if check_tree {
        wait_child(child, Instant::now() + Duration::from_secs(3))
    } else {
        child.wait()
    }
}

pub(crate) fn stop_failed_start(
    child: &mut std::process::Child,
    check_tree: bool,
) -> (io::Result<std::process::ExitStatus>, bool) {
    let signal = kill_group(child.id());
    let _ = child.kill();
    let status = reap_child(child, check_tree);
    if !check_tree {
        return (status, false);
    }
    let confirmed = status.is_ok()
        && signal
            .and_then(|()| wait_group_empty(child.id(), Instant::now() + Duration::from_secs(3)))
            .is_ok();
    (status, confirmed)
}

pub(crate) fn exited_without_reaping(id: u32) -> io::Result<bool> {
    #[repr(C, align(8))]
    struct SignalInfo([u8; 128]);
    unsafe extern "C" {
        fn waitid(kind: i32, id: u32, info: *mut SignalInfo, options: i32) -> i32;
    }
    let mut info = SignalInfo([0; 128]);
    // WNOWAIT leaves the exited leader as a zombie, pinning its PID until
    // the caller has signalled the group and explicitly reaped the leader.
    // SAFETY: the aligned buffer is large enough for Linux siginfo_t and the
    // call only writes to it while this stack frame remains alive.
    if unsafe { waitid(1, id, &mut info, 4 | 1 | 0x0100_0000) } != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(i32::from_ne_bytes(info.0[..4].try_into().map_err(io::Error::other)?) != 0)
}
