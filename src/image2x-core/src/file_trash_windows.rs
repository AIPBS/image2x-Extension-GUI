//! Native recycle-bin operation on Windows.

use std::ffi::c_void;
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::path::Path;
use std::ptr;

#[repr(C)]
struct FileOperation {
    window: *mut c_void,
    function: u32,
    from: *const u16,
    to: *const u16,
    flags: u16,
    aborted: i32,
    mappings: *mut c_void,
    title: *const u16,
}

#[link(name = "shell32")]
unsafe extern "system" {
    fn SHFileOperationW(operation: *mut FileOperation) -> i32;
}

pub fn trash(path: &Path) -> io::Result<()> {
    let absolute = std::path::absolute(path)?;
    let mut from: Vec<u16> = absolute.as_os_str().encode_wide().collect();
    if from.contains(&0) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "path contains NUL",
        ));
    }
    from.extend([0, 0]);
    let mut operation = FileOperation {
        window: ptr::null_mut(),
        function: 3,
        from: from.as_ptr(),
        to: ptr::null(),
        flags: 0x0040 | 0x0010 | 0x0400 | 0x0004,
        aborted: 0,
        mappings: ptr::null_mut(),
        title: ptr::null(),
    };
    // SAFETY: the double-NUL path and operation remain valid for this synchronous call.
    let result = unsafe { SHFileOperationW(&mut operation) };
    if result != 0 || operation.aborted != 0 {
        return Err(io::Error::other(format!(
            "recycle-bin operation failed: {result}"
        )));
    }
    Ok(())
}
