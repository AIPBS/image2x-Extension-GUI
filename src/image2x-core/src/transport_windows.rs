//! Qt-compatible, local-only Windows named-pipe transport.

use std::ffi::{c_void, OsStr};
use std::fs::File;
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::io::FromRawHandle;
use std::path::Path;
use std::ptr;
use std::thread;

use anyhow::{Context, Result};

type Handle = *mut c_void;

#[repr(C)]
struct SecurityAttributes {
    length: u32,
    descriptor: *mut c_void,
    inherit: i32,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateNamedPipeW(
        name: *const u16,
        open_mode: u32,
        pipe_mode: u32,
        max_instances: u32,
        out_size: u32,
        in_size: u32,
        timeout: u32,
        security: *const SecurityAttributes,
    ) -> Handle;
    fn ConnectNamedPipe(pipe: Handle, overlapped: *mut c_void) -> i32;
    fn LocalFree(memory: *mut c_void) -> *mut c_void;
    fn OpenProcess(access: u32, inherit: i32, process_id: u32) -> Handle;
    fn WaitForSingleObject(handle: Handle, milliseconds: u32) -> u32;
    fn CloseHandle(handle: Handle) -> i32;
}

#[link(name = "advapi32")]
unsafe extern "system" {
    fn ConvertStringSecurityDescriptorToSecurityDescriptorW(
        sddl: *const u16,
        revision: u32,
        descriptor: *mut *mut c_void,
        size: *mut u32,
    ) -> i32;
}

fn wide(value: &OsStr) -> Vec<u16> {
    value.encode_wide().chain(std::iter::once(0)).collect()
}

pub fn watch_parent(pid: u32) -> Result<()> {
    // A process handle pins the Qt process identity even if its PID is reused.
    // SAFETY: OpenProcess takes only scalar values and returns an owned handle.
    let handle = unsafe { OpenProcess(0x0010_0000, 0, pid) };
    if handle.is_null() {
        return Err(io::Error::last_os_error()).context("open UI process");
    }
    // Move the owned handle as an integer because opaque Windows handles do not
    // implement Send. It is closed exactly once by the watcher.
    let raw = handle as usize;
    if let Err(error) = thread::Builder::new().spawn(move || {
        let handle = raw as Handle;
        // SAFETY: the watcher exclusively owns the live process handle.
        let result = unsafe { WaitForSingleObject(handle, u32::MAX) };
        // SAFETY: no other thread owns or closes this handle.
        unsafe {
            CloseHandle(handle);
        }
        if result != 0 {
            eprintln!("image2x-core: unable to monitor UI process");
        }
        // Closing the backend closes its pipe and all kill-on-close job handles.
        std::process::exit(if result == 0 { 0 } else { 1 });
    }) {
        // SAFETY: thread creation failed, so ownership never left this thread.
        unsafe {
            CloseHandle(handle);
        }
        return Err(error).context("start UI process watcher");
    }
    Ok(())
}

struct Descriptor(*mut c_void);

impl Descriptor {
    fn new() -> io::Result<Self> {
        let sddl = wide(OsStr::new("D:P(A;;GA;;;OW)(A;;GA;;;SY)"));
        let mut descriptor = ptr::null_mut();
        // SAFETY: the NUL-terminated SDDL and output pointer remain valid for the call.
        if unsafe {
            ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.as_ptr(),
                1,
                &mut descriptor,
                ptr::null_mut(),
            )
        } == 0
        {
            return Err(io::Error::last_os_error());
        }
        Ok(Self(descriptor))
    }
}

impl Drop for Descriptor {
    fn drop(&mut self) {
        // SAFETY: the descriptor is allocated by the Windows conversion API.
        unsafe {
            LocalFree(self.0);
        }
    }
}

fn create(name: &[u16], descriptor: &Descriptor, first: bool) -> io::Result<File> {
    let security = SecurityAttributes {
        length: std::mem::size_of::<SecurityAttributes>() as u32,
        descriptor: descriptor.0,
        inherit: 0,
    };
    let access = 3 | if first { 0x0008_0000 } else { 0 };
    // PIPE_REJECT_REMOTE_CLIENTS prevents network access; the DACL limits
    // local connections to the pipe owner and SYSTEM. FIRST rejects squatting.
    // SAFETY: pointers reference live, NUL-terminated name and security data.
    let handle =
        unsafe { CreateNamedPipeW(name.as_ptr(), access, 0x8, 255, 65536, 65536, 0, &security) };
    if handle as isize == -1 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: the successful API call returned a new owned pipe handle.
    Ok(unsafe { File::from_raw_handle(handle) })
}

pub fn serve(socket: &Path, application_directory: &Path) -> Result<()> {
    let name = socket
        .as_os_str()
        .to_str()
        .context("pipe name is not valid Unicode")?;
    if name.is_empty() || name.contains(['\\', '/', '\0']) {
        anyhow::bail!("invalid local pipe name");
    }
    let name = wide(OsStr::new(&format!(r"\\.\pipe\{name}")));
    let descriptor = Descriptor::new().context("create pipe security descriptor")?;
    let mut listener = create(&name, &descriptor, true).context("create initial named pipe")?;
    loop {
        use std::os::windows::io::AsRawHandle;
        // SAFETY: listener owns a live synchronous named-pipe server handle.
        if unsafe { ConnectNamedPipe(listener.as_raw_handle(), ptr::null_mut()) } == 0 {
            let error = io::Error::last_os_error();
            if error.raw_os_error() != Some(535) {
                return Err(error).context("accept named pipe");
            }
        }
        // Keep an instance alive while handing off the connected handle, so
        // another process cannot recreate the pipe name between connections.
        let next = create(&name, &descriptor, false).context("create next named pipe")?;
        let connected = std::mem::replace(&mut listener, next);
        let application_directory = application_directory.to_path_buf();
        thread::Builder::new()
            .spawn(move || {
                let result = connected
                    .try_clone()
                    .context("duplicate named pipe")
                    .and_then(|reader| {
                        super::handle_connection(reader, connected, &application_directory)
                    });
                if let Err(error) = result {
                    eprintln!("image2x-core: connection failed: {error:#}");
                }
            })
            .context("create named-pipe worker")?;
    }
}
