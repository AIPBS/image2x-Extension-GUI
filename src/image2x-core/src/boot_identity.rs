//! Identify the current boot without persisting machine identity.

use std::io;

#[cfg(target_os = "linux")]
pub(crate) fn current() -> io::Result<String> {
    let value = std::fs::read_to_string("/proc/sys/kernel/random/boot_id")?;
    let value = value.trim();
    if value.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "empty boot identifier",
        ));
    }
    Ok(value.to_owned())
}

#[cfg(target_os = "macos")]
pub(crate) fn current() -> io::Result<String> {
    // The request waits for this fixed system helper; no input enters its argv.
    let output = std::process::Command::new("/usr/sbin/sysctl")
        .args(["-n", "kern.boottime"])
        .output()?;
    if !output.status.success() {
        return Err(io::Error::other(format!(
            "boot query failed: {}",
            output.status
        )));
    }
    let value = String::from_utf8(output.stdout).map_err(io::Error::other)?;
    let value = value.trim();
    if value.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "empty boot identifier",
        ));
    }
    Ok(value.to_owned())
}

#[cfg(windows)]
pub(crate) fn current() -> io::Result<String> {
    use std::ffi::c_void;

    #[repr(C)]
    struct BootEnvironment {
        identifier: [u8; 16],
        firmware_type: u32,
        boot_flags: u64,
    }

    #[link(name = "ntdll")]
    unsafe extern "system" {
        fn NtQuerySystemInformation(
            class: u32,
            information: *mut c_void,
            length: u32,
            returned: *mut u32,
        ) -> i32;
    }

    let mut info = BootEnvironment {
        identifier: [0; 16],
        firmware_type: 0,
        boot_flags: 0,
    };
    let mut returned = 0;
    // SAFETY: the writable structure and length match the Windows boot-environment query.
    let status = unsafe {
        NtQuerySystemInformation(
            90,
            &mut info as *mut _ as *mut c_void,
            std::mem::size_of::<BootEnvironment>() as u32,
            &mut returned,
        )
    };
    if status < 0 || returned < 16 || info.identifier.iter().all(|byte| *byte == 0) {
        return Err(io::Error::other(format!("boot query failed: {status:#x}")));
    }
    Ok(info
        .identifier
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect())
}

#[cfg(not(any(target_os = "linux", target_os = "macos", windows)))]
pub(crate) fn current() -> io::Result<String> {
    Err(io::Error::new(
        io::ErrorKind::Unsupported,
        "boot identification is unavailable",
    ))
}
