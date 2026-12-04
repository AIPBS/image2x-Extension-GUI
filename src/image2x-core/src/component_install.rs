//! Component inventory and transactional installation orchestration.

use std::io::{self, Write};
use std::path::Path;

use serde::Serialize;

use crate::installer_support::{InstallLock, Workspace};

#[derive(Serialize)]
pub struct Inventory {
    pub missing_distributable: bool,
    pub missing_proprietary: bool,
}

pub fn inventory(runtime: &Path, models: &Path) -> Inventory {
    let still = crate::runtime::runtime_records_from_root(runtime)
        .into_iter()
        .filter(|record| {
            !matches!(
                record.engine,
                "rife-ncnn-vulkan" | "ifrnet-ncnn-vulkan" | "cain-ncnn-vulkan" | "dain-ncnn-vulkan"
            )
        })
        .any(|record| !record.available);
    let frames = [
        "rife-ncnn-vulkan",
        "ifrnet-ncnn-vulkan",
        "cain-ncnn-vulkan",
        "dain-ncnn-vulkan",
    ]
    .into_iter()
    .any(|name| {
        let executable = runtime.join(name).join(name);
        !runtime.join(name).is_dir()
            || !executable.is_file()
            || !crate::runtime::is_executable(&executable)
    });
    let missing_proprietary = crate::manifest::PROPRIETARY_MODELS.iter().any(|model| {
        ["bin", "param"].into_iter().any(|ext| {
            !models
                .join("realesrgan-ncnn-vulkan/models")
                .join(format!("{model}.{ext}"))
                .is_file()
        })
    });
    Inventory {
        missing_distributable: still || frames,
        missing_proprietary,
    }
}

/// Hold the destination lock through staging, publication, and child reaping.
pub fn install(application: &Path, runtime: &Path, models: &Path, mode: &str) -> io::Result<()> {
    if !application.is_dir() {
        return Err(io::Error::new(
            io::ErrorKind::NotFound,
            "application directory does not exist",
        ));
    }
    let (public, nonfree, maximum) = match mode {
        "distributable" => (true, false, 10),
        "non-free" => (false, true, 1),
        "all" => (true, true, 11),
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
    if public {
        writeln!(io::stdout(), "IMAGE2X_PHASE distributable")?;
        progress(0)?;
        let work = Workspace::new(runtime)?;
        crate::install_public::install(runtime, &work, progress)?;
    }
    if nonfree {
        writeln!(io::stdout(), "IMAGE2X_PHASE non-free")?;
        progress(if public { 10 } else { 0 })?;
        crate::install_nonfree::install(models)?;
        progress(maximum)?;
    }
    Ok(())
}
