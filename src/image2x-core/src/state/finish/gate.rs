//! Persistent, exclusive ownership of desktop finish-action cleanup.

use std::fs::{File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::OnceLock;

static PATH: OnceLock<PathBuf> = OnceLock::new();

/// Configure the shared per-user gate before accepting requests.
pub fn configure(path: &Path) -> io::Result<()> {
    if path.as_os_str().is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "empty finish gate path",
        ));
    }
    if let Some(parent) = path.parent().filter(|value| !value.as_os_str().is_empty()) {
        std::fs::create_dir_all(parent)?;
    }
    PATH.set(path.to_owned())
        .map_err(|_| io::Error::other("finish gate already configured"))
}

pub(crate) fn path() -> io::Result<&'static Path> {
    PATH.get()
        .map(PathBuf::as_path)
        .ok_or_else(|| io::Error::other("finish gate is not configured"))
}

/// The file lock remains owned by the guard until cleanup is confirmed.
pub(crate) struct Gate {
    file: File,
}

impl Gate {
    fn open() -> io::Result<Self> {
        let mut options = OpenOptions::new();
        options.read(true).write(true).create_new(true);
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
        let (file, created) = match options.open(path()?) {
            Ok(file) => (file, true),
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => (
                OpenOptions::new().read(true).write(true).open(path()?)?,
                false,
            ),
            Err(error) => return Err(error),
        };
        // The OS releases this exclusive lock if the guard dies. The durable
        // pending marker remains, so a later process still fails closed.
        if created {
            // Another opener can only inspect this not-yet-initialized file;
            // wait for that brief inspection so creation cannot leave it empty.
            file.lock()?;
        } else {
            file.try_lock().map_err(io::Error::other)?;
        }
        let mut gate = Self { file };
        if created {
            gate.write_state(b"clean\n")?;
        }
        let mut state = String::new();
        gate.file.seek(SeekFrom::Start(0))?;
        std::io::Read::by_ref(&mut gate.file)
            .take(128)
            .read_to_string(&mut state)?;
        if state
            .strip_prefix("reserved-linux-v1\n")
            .and_then(|value| value.strip_suffix('\n'))
            .filter(|value| valid_boot(value))
            .is_some()
        {
            // This state is written before authorization. Once its lock is
            // available, the owner cannot start a power child from it.
            gate.write_state(b"clean\n")?;
            return Ok(gate);
        }
        if let Some(rest) = state
            .strip_prefix("running-linux-v1\n")
            .and_then(|value| value.strip_suffix('\n'))
        {
            let mut lines = rest.lines();
            if let (Some(saved), Some(group), None) = (lines.next(), lines.next(), lines.next()) {
                let group = group.parse::<i32>().ok().filter(|value| *value > 0);
                if let Some(group) = group {
                    if valid_boot(saved)
                        && (saved != crate::state::boot_identity::current()?
                            || crate::platform::finish_unix::group_absent(group as u32)?)
                    {
                        gate.write_state(b"clean\n")?;
                        return Ok(gate);
                    }
                }
            }
        }
        if let Some(saved) = state
            .strip_prefix("pending-linux-v1\n")
            .and_then(|value| value.strip_suffix('\n'))
            .filter(|value| valid_boot(value))
        {
            // A new kernel boot cannot retain any process from the recorded
            // boot. A same-boot record stays pending unless its guard confirms.
            if saved != crate::state::boot_identity::current()? {
                gate.write_state(b"clean\n")?;
                return Ok(gate);
            }
        }
        if state != "clean\n" {
            return Err(io::Error::other(
                "previous finish child cleanup was not confirmed",
            ));
        }
        Ok(gate)
    }

    fn write_state(&mut self, value: &[u8]) -> io::Result<()> {
        self.file.set_len(0)?;
        self.file.seek(SeekFrom::Start(0))?;
        self.file.write_all(value)?;
        self.file.sync_all()
    }

    pub(crate) fn begin() -> io::Result<Self> {
        let mut gate = Self::open()?;
        let boot = crate::state::boot_identity::current()?;
        gate.write_state(format!("reserved-linux-v1\n{boot}\n").as_bytes())?;
        Ok(gate)
    }

    pub(crate) fn authorize(&mut self) -> io::Result<()> {
        let boot = crate::state::boot_identity::current()?;
        self.write_state(format!("pending-linux-v1\n{boot}\n").as_bytes())
    }

    pub(crate) fn confirm(&mut self) -> io::Result<()> {
        self.write_state(b"clean\n")
    }

    pub(crate) fn record_group(&mut self, id: u32) -> io::Result<()> {
        let boot = crate::state::boot_identity::current()?;
        self.write_state(format!("running-linux-v1\n{boot}\n{id}\n").as_bytes())
    }
}

fn valid_boot(value: &str) -> bool {
    value.len() == 36
        && value.bytes().enumerate().all(|(index, byte)| {
            if matches!(index, 8 | 13 | 18 | 23) {
                byte == b'-'
            } else {
                byte.is_ascii_hexdigit()
            }
        })
}

pub(crate) fn check_ready() -> io::Result<()> {
    Gate::open().map(|_| ())
}

pub(crate) fn hold() -> io::Result<Gate> {
    Gate::open()
}
