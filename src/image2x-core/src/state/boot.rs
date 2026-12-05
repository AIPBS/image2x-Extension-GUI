//! Identify the current boot without persisting machine identity.

use std::io;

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
