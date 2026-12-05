//! Transactional installation phases.

use std::io::{self, Write};
use std::path::Path;

use super::install_optional_caffe;
use crate::install::installer_support::{InstallLock, Workspace};

/// Hold the destination lock through staging, publication, and child reaping.
pub fn install(application: &Path, runtime: &Path, models: &Path, mode: &str) -> io::Result<()> {
    if !application.is_dir() {
        return Err(io::Error::new(
            io::ErrorKind::NotFound,
            "application directory does not exist",
        ));
    }
    if mode == "caffe" {
        writeln!(io::stdout(), "IMAGE2X_PHASE caffe")?;
        io::stdout().flush()?;
        return install_optional_caffe(runtime);
    }
    let (public, nonfree, maximum) = match mode {
        "distributable" => (true, false, 12),
        "non-free" => (false, true, 1),
        "all" => (true, true, 13),
        _ => {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid component mode",
            ))
        }
    };
    let _runtime_lock = if public {
        Some(InstallLock::acquire(runtime)?)
    } else {
        None
    };
    if nonfree {
        std::fs::create_dir_all(models)?;
    }
    let shared_root =
        public && nonfree && std::fs::canonicalize(runtime)? == std::fs::canonicalize(models)?;
    let _model_lock = if nonfree && !shared_root {
        Some(InstallLock::acquire(models)?)
    } else {
        None
    };
    let progress = |done: usize| -> io::Result<()> {
        writeln!(io::stdout(), "IMAGE2X_PROGRESS {done} {maximum}")?;
        io::stdout().flush()
    };
    let mut errors = Vec::new();
    if public {
        writeln!(io::stdout(), "IMAGE2X_PHASE distributable")?;
        progress(0)?;
        let work = Workspace::new(runtime)?;
        if let Err(error) = crate::install::install_public::install(runtime, &work, &progress) {
            if matches!(
                error.kind(),
                io::ErrorKind::BrokenPipe | io::ErrorKind::Interrupted
            ) {
                return Err(error);
            }
            writeln!(
                io::stdout(),
                "Public archive components were not fully installed: {error}"
            )?;
            errors.push(format!("public archive components: {error}"));
            progress(10)?;
        }
        if let Err(error) =
            crate::install::install_source::install(application, runtime, &work, &progress)
        {
            writeln!(
                io::stdout(),
                "Source-built engines were not installed: {error}"
            )?;
            progress(12)?;
            errors.push(format!("source-built engines: {error}"));
        }
    }
    if nonfree {
        writeln!(io::stdout(), "IMAGE2X_PHASE non-free")?;
        progress(if public { 12 } else { 0 })?;
        match crate::install::install_nonfree::install(models) {
            Ok(()) => progress(maximum)?,
            Err(error)
                if matches!(
                    error.kind(),
                    io::ErrorKind::BrokenPipe | io::ErrorKind::Interrupted
                ) =>
            {
                return Err(error)
            }
            Err(error) => {
                writeln!(
                    io::stdout(),
                    "Non-free models were not fully installed: {error}"
                )?;
                errors.push(format!("non-free models: {error}"));
            }
        }
    }
    if errors.is_empty() {
        Ok(())
    } else {
        let message = errors.join("; ");
        writeln!(
            io::stdout(),
            "IMAGE2X_INSTALL_ERROR {}",
            message.replace(['\r', '\n'], " ")
        )?;
        io::stdout().flush()?;
        Err(io::Error::other(message))
    }
}
