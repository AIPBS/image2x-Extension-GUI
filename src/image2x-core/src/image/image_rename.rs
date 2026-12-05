//! Atomic no-replace publication on the destination filesystem.
use std::io;
use std::path::Path;

#[cfg(target_os = "linux")]
pub(crate) fn no_replace(source: &Path, destination: &Path) -> io::Result<()> {
    use std::ffi::CString;
    use std::os::unix::ffi::OsStrExt;
    extern "C" {
        fn renameat2(old_dir: i32, old: *const i8, new_dir: i32, new: *const i8, flags: u32)
            -> i32;
    }
    let old = CString::new(source.as_os_str().as_bytes())
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "source contains NUL"))?;
    let new = CString::new(destination.as_os_str().as_bytes())
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "destination contains NUL"))?;
    // SAFETY: both C strings are NUL-terminated and live through the call.
    let result = unsafe { renameat2(-100, old.as_ptr(), -100, new.as_ptr(), 1) };
    if result == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

#[cfg(not(target_os = "linux"))]
pub(crate) fn no_replace(source: &Path, destination: &Path) -> io::Result<()> {
    std::fs::hard_link(source, destination)?;
    std::fs::remove_file(source)
}
