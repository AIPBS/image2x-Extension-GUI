//! Source-built Linux engine staging under the existing installation lock.
use crate::install::installer_support::{copy_tree, run, Workspace};
use std::ffi::OsStr;
use std::fs;
use std::io;
use std::path::Path;

pub(crate) fn install(
    application: &Path,
    runtime: &Path,
    work: &Workspace,
    progress: &impl Fn(usize) -> io::Result<()>,
) -> io::Result<()> {
    let engines = [
        ("anime4k", "Anime4KCPP_CLI", "libAnime4KCPPCore.so"),
        ("waifu2x-converter", "waifu2x-converter-cpp", "libw2xc.so"),
    ];
    let records = crate::runtime::runtime_records_from_root(runtime);
    let missing = |name: &str| {
        !records
            .iter()
            .any(|record| record.engine == name && record.available)
    };
    let packaged = [
        application.join("../share/image2x/engines"),
        application.join("dependencies/distributable"),
    ];
    let definitions = [
        application.join("engine-build"),
        application.join("src/engine-build"),
    ]
    .into_iter()
    .find(|path| path.join("CMakeLists.txt").is_file());
    let mut errors = Vec::new();
    for (index, (name, executable, library)) in engines.iter().enumerate() {
        if missing(name) {
            let outcome = (|| -> io::Result<()> {
                let source_root = if let Some(root) = packaged.iter().find(|root| {
                    let directory = root.join(name);
                    directory.join(executable).is_file()
                        && crate::runtime::is_executable(&directory.join(executable))
                        && directory.join(library).is_file()
                        && directory.join("LICENSE").is_file()
                        && (*name != "waifu2x-converter" || directory.join("models_rgb").is_dir())
                }) {
                    root.clone()
                } else {
                    if std::env::var_os("FLATPAK_ID").is_some() {
                        return Err(io::Error::new(
                            io::ErrorKind::NotFound,
                            "Flatpak engine payload is unavailable",
                        ));
                    }
                    let definitions = definitions.as_ref().ok_or_else(|| {
                        io::Error::new(
                            io::ErrorKind::NotFound,
                            "engine source-build definitions are unavailable",
                        )
                    })?;
                    let build = work.path().join(format!("engine-build-{index}"));
                    run(
                        "cmake",
                        &[
                            OsStr::new("-S"),
                            definitions.as_os_str(),
                            OsStr::new("-B"),
                            build.as_os_str(),
                        ],
                    )?;
                    let build_target = if *name == "anime4k" {
                        "anime4k_source"
                    } else {
                        "converter_source"
                    };
                    run(
                        "cmake",
                        &[
                            OsStr::new("--build"),
                            build.as_os_str(),
                            OsStr::new("--target"),
                            OsStr::new(build_target),
                            OsStr::new("--parallel"),
                        ],
                    )?;
                    build.join("runtime")
                };
                let source = source_root.join(name);
                if !crate::runtime::is_executable(&source.join(executable))
                    || !source.join(library).is_file()
                    || !source.join("LICENSE").is_file()
                    || (*name == "waifu2x-converter" && !source.join("models_rgb").is_dir())
                {
                    return Err(io::Error::other(format!(
                        "source build did not produce a complete {name} runtime"
                    )));
                }
                let target = runtime.join(name);
                if fs::symlink_metadata(&target).is_ok_and(|m| m.file_type().is_symlink()) {
                    return Err(io::Error::other(
                        "refusing symbolic-link installation target",
                    ));
                }
                let stage = work.path().join(format!("source-ready-{index}"));
                copy_tree(&source, &stage)?;
                if target.exists() {
                    copy_tree(&target, &stage)?;
                    for entry in fs::read_dir(&source)? {
                        let entry = entry?;
                        if entry.file_name() == "models_rgb" && target.join("models_rgb").is_dir() {
                            continue;
                        }
                        let item = entry.path();
                        let destination = stage.join(entry.file_name());
                        if entry.file_type()?.is_dir() {
                            copy_tree(&item, &destination)?;
                        } else if entry.file_type()?.is_file() {
                            fs::copy(&item, &destination)?;
                            fs::set_permissions(&destination, fs::metadata(&item)?.permissions())?;
                        } else {
                            return Err(io::Error::other("unsupported source runtime entry"));
                        }
                    }
                }
                let backup = runtime.join(format!(
                    ".image2x-source-backup-{}-{index}",
                    std::process::id()
                ));
                if backup.exists() {
                    return Err(io::Error::new(
                        io::ErrorKind::AlreadyExists,
                        "engine backup already exists",
                    ));
                }
                let existed = target.exists();
                if existed {
                    fs::rename(&target, &backup)?;
                }
                if let Err(error) = fs::rename(&stage, &target) {
                    if existed {
                        fs::rename(&backup, &target).map_err(|rollback| io::Error::other(format!(
                        "engine installation failed: {error}; rollback failed: {rollback}; backup retained at {}", backup.display())))?;
                    }
                    return Err(error);
                }
                if existed {
                    fs::remove_dir_all(&backup)?;
                }
                Ok(())
            })();
            match outcome {
                Ok(()) => println!("Installed {name}."),
                Err(error) => errors.push(format!("{name}: {error}")),
            }
        }
        progress(index + 11)?;
    }
    if errors.is_empty() {
        Ok(())
    } else {
        Err(io::Error::other(errors.join("; ")))
    }
}
