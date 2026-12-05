//! Private staging, locking and supervised platform tools for component installation.

use std::ffi::OsStr;
use std::fs::{self, File, OpenOptions};
use std::io;
use std::path::{Path, PathBuf};
use std::process::{Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};

pub struct InstallLock(File);

impl InstallLock {
    pub fn acquire(root: &Path) -> io::Result<Self> {
        fs::create_dir_all(root)?;
        let mut options = OpenOptions::new();
        options.create(true).truncate(false).write(true);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.mode(0o600);
            #[cfg(target_os = "linux")]
            options.custom_flags(0x20000); // O_NOFOLLOW rejects a substituted lock symlink.
        }
        let file = options.open(root.join(".image2x-install.lock"))?;
        #[cfg(unix)]
        {
            use std::os::fd::AsRawFd;
            unsafe extern "C" {
                fn flock(fd: i32, operation: i32) -> i32;
            }
            // SAFETY: fd belongs to file and remains open until this guard drops.
            // The nonblocking exclusive lock prevents concurrent installers from
            // replacing the same tree; children do not inherit the CLOEXEC fd.
            if unsafe { flock(file.as_raw_fd(), 2 | 4) } != 0 {
                return Err(io::Error::last_os_error());
            }
        }
        Ok(Self(file))
    }
}

impl Drop for InstallLock {
    fn drop(&mut self) {
        // The OS releases the advisory lock when this guard's file is closed.
        let _ = self.0.metadata();
    }
}

pub struct Workspace {
    path: PathBuf,
    retain: bool,
}

impl Workspace {
    pub fn new(root: &Path) -> io::Result<Self> {
        static NEXT: AtomicU64 = AtomicU64::new(0);
        for _ in 0..64 {
            let dir = root.join(format!(
                ".image2x-stage-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            ));
            #[cfg(unix)]
            let created = {
                use std::os::unix::fs::DirBuilderExt;
                fs::DirBuilder::new().mode(0o700).create(&dir)
            };
            #[cfg(not(unix))]
            let created = fs::DirBuilder::new().create(&dir);
            match created {
                Ok(()) => {
                    return Ok(Self {
                        path: dir,
                        retain: false,
                    })
                }
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(error),
            }
        }
        Err(io::Error::new(
            io::ErrorKind::AlreadyExists,
            "unable to reserve installation staging directory",
        ))
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    pub fn retain(&mut self) {
        self.retain = true;
    }
}

impl Drop for Workspace {
    fn drop(&mut self) {
        // Only the exclusively created private staging directory is removed.
        if !self.retain {
            let _ = fs::remove_dir_all(&self.path);
        }
    }
}

pub fn command(program: &str, args: &[&OsStr]) -> Command {
    let mut command = Command::new(program);
    command.args(args).stdin(Stdio::null());
    #[cfg(unix)]
    {
        use std::os::unix::process::CommandExt;
        command.process_group(0);
        #[cfg(target_os = "linux")]
        {
            let parent = std::process::id();
            // If the supervisor dies, the kernel terminates its immediate child.
            // SAFETY: pre_exec performs only syscalls and constructs OS errors.
            unsafe {
                command.pre_exec(move || {
                    unsafe extern "C" {
                        fn prctl(option: i32, ...) -> i32;
                        fn getppid() -> i32;
                    }
                    if prctl(1, 15, 0, 0, 0) != 0 {
                        return Err(io::Error::last_os_error());
                    }
                    if getppid() != parent as i32 {
                        return Err(io::Error::from_raw_os_error(3));
                    }
                    Ok(())
                });
            }
        }
    }
    command
}

pub fn run(program: &str, args: &[&OsStr]) -> io::Result<()> {
    // The request waits for and reaps the child before continuing the transaction.
    let status = command(program, args).status()?;
    if status.success() {
        Ok(())
    } else {
        Err(io::Error::other(format!("{program} failed: {status}")))
    }
}

pub fn capture(program: &str, args: &[&OsStr]) -> io::Result<Output> {
    let output = command(program, args).output()?;
    if output.status.success() {
        Ok(output)
    } else {
        Err(io::Error::other(format!(
            "{program} failed: {}",
            String::from_utf8_lossy(&output.stderr)
        )))
    }
}

pub fn download(url: &str, path: &Path) -> io::Result<()> {
    run(
        "curl",
        &[
            OsStr::new("--fail"),
            OsStr::new("--location"),
            OsStr::new("--retry"),
            OsStr::new("3"),
            OsStr::new("--proto"),
            OsStr::new("=https"),
            OsStr::new("--proto-redir"),
            OsStr::new("=https"),
            OsStr::new("--connect-timeout"),
            OsStr::new("30"),
            OsStr::new("--max-time"),
            OsStr::new("3600"),
            OsStr::new("--progress-bar"),
            OsStr::new("--output"),
            path.as_os_str(),
            OsStr::new("--"),
            OsStr::new(url),
        ],
    )
}

pub fn verify(path: &Path, digest: &str) -> io::Result<()> {
    let output = capture("sha256sum", &[OsStr::new("--"), path.as_os_str()])?;
    let actual = std::str::from_utf8(&output.stdout)
        .map_err(io::Error::other)?
        .split_whitespace()
        .next()
        .unwrap_or("");
    if actual != digest {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("checksum mismatch for {}", path.display()),
        ));
    }
    Ok(())
}

pub fn copy_tree(source: &Path, destination: &Path) -> io::Result<()> {
    fs::create_dir_all(destination)?;
    for entry in fs::read_dir(source)? {
        let entry = entry?;
        let source = entry.path();
        let destination = destination.join(entry.file_name());
        let metadata = fs::symlink_metadata(&source)?;
        if metadata.file_type().is_symlink() {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                format!("refusing symbolic link: {}", source.display()),
            ));
        }
        if metadata.is_dir() {
            copy_tree(&source, &destination)?;
        } else if metadata.is_file() {
            fs::copy(&source, &destination)?;
            fs::set_permissions(&destination, metadata.permissions())?;
        } else {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "unsupported file in component tree",
            ));
        }
    }
    Ok(())
}
