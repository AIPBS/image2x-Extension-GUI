//! Installation of the pinned distributable engines and public model bundle.

use std::ffi::OsStr;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use crate::install::installer_manifest::{Bundle, BUNDLES, MODEL_ARCHIVE, MODEL_SHA256, MODEL_URL};
use crate::install::installer_support::{copy_tree, download, run, verify, Workspace};

pub fn install(
    runtime: &Path,
    work: &Workspace,
    progress: impl Fn(usize) -> io::Result<()>,
) -> io::Result<()> {
    let models = work.path().join("public-models");
    fs::create_dir(&models)?;
    if let Some(source) = std::env::var_os("MODEL_SOURCE_DIRECTORY").filter(|v| !v.is_empty()) {
        copy_tree(Path::new(&source), &models)?;
    } else {
        let archive = work.path().join(MODEL_ARCHIVE);
        fetch(
            MODEL_ARCHIVE,
            MODEL_URL,
            MODEL_SHA256,
            "MODEL_CACHE_DIRECTORY",
            &archive,
        )?;
        run(
            "tar",
            &[
                OsStr::new("-xzf"),
                archive.as_os_str(),
                OsStr::new("-C"),
                models.as_os_str(),
                OsStr::new("--strip-components=1"),
                OsStr::new("--no-same-owner"),
                OsStr::new("--no-same-permissions"),
            ],
        )?;
    }
    progress(1)?;
    for (index, bundle) in BUNDLES.iter().enumerate() {
        install_bundle(runtime, work, &models, bundle, index)?;
        progress(index + 2)?;
    }
    Ok(())
}

fn fetch(name: &str, url: &str, digest: &str, cache_var: &str, output: &Path) -> io::Result<()> {
    let cache = std::env::var_os(cache_var)
        .filter(|v| !v.is_empty())
        .map(PathBuf::from);
    let cached = cache.as_ref().map(|path| path.join(name));
    if let Some(path) = cached.as_ref().filter(|path| path.is_file()) {
        fs::copy(path, output)?;
    } else {
        writeln_progress(&format!("Downloading {name}..."))?;
        download(url, output)?;
    }
    verify(output, digest)?;
    if let (Some(dir), Some(path)) = (cache, cached) {
        if !path.exists() {
            fs::create_dir_all(dir)?;
            crate::files::file_service::persist(&path, output)?;
        }
    }
    Ok(())
}

fn install_bundle(
    runtime: &Path,
    work: &Workspace,
    models: &Path,
    bundle: &Bundle,
    index: usize,
) -> io::Result<()> {
    let target = runtime.join(bundle.name);
    let marker = target.join(".image2x-runtime.sha256");
    if fs::read_to_string(&marker)
        .map(|s| s.trim() == bundle.sha256)
        .unwrap_or(false)
        && crate::runtime::is_executable(&target.join(bundle.name))
        && bundle
            .models
            .iter()
            .all(|model| target.join(model).is_dir())
    {
        writeln_progress(&format!(
            "Runtime {} is already current; skipping download.",
            bundle.name
        ))?;
        return Ok(());
    }
    let archive = work.path().join(bundle.archive);
    fetch(
        bundle.archive,
        bundle.url,
        bundle.sha256,
        "RUNTIME_CACHE_DIRECTORY",
        &archive,
    )?;
    let extracted = work.path().join(format!("extract-{index}"));
    fs::create_dir(&extracted)?;
    run(
        "unzip",
        &[
            OsStr::new("-q"),
            archive.as_os_str(),
            OsStr::new("-d"),
            extracted.as_os_str(),
        ],
    )?;
    let entries = fs::read_dir(&extracted)?.collect::<io::Result<Vec<_>>>()?;
    if entries.len() != 1 || !entries[0].file_type()?.is_dir() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("unexpected archive layout: {}", bundle.archive),
        ));
    }
    let extracted_root = entries[0].path();
    let executable = extracted_root.join(bundle.name);
    if !executable.is_file() || !crate::runtime::is_executable(&executable) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("archive missing executable: {}", bundle.name),
        ));
    }
    let stage = work.path().join(format!("ready-{index}"));
    fs::create_dir(&stage)?;
    if fs::symlink_metadata(&target)
        .map(|metadata| metadata.file_type().is_symlink())
        .unwrap_or(false)
    {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "refusing symbolic-link installation target",
        ));
    }
    if target.exists() {
        copy_tree(&target, &stage)?;
    }
    copy_tree(&extracted_root, &stage)?;
    let model_source = models.join(bundle.name);
    if model_source.is_dir() {
        copy_tree(&model_source, &stage)?;
    }
    for model in bundle.models {
        if !stage.join(model).is_dir() {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                format!("{} is missing model {model}", bundle.name),
            ));
        }
    }
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        fs::set_permissions(stage.join(bundle.name), fs::Permissions::from_mode(0o700))?;
    }
    fs::write(
        stage.join(".image2x-runtime.sha256"),
        format!("{}\n", bundle.sha256),
    )?;
    let backup = runtime.join(format!(".image2x-backup-{}-{index}", std::process::id()));
    if backup.exists() {
        return Err(io::Error::new(
            io::ErrorKind::AlreadyExists,
            format!("backup already exists: {}", backup.display()),
        ));
    }
    let existed = target.exists();
    if existed {
        fs::rename(&target, &backup)?;
    }
    if let Err(error) = fs::rename(&stage, &target) {
        if existed {
            fs::rename(&backup, &target).map_err(|rollback| {
                io::Error::other(format!(
                    "install failed: {error}; rollback failed: {rollback}; backup retained at {}",
                    backup.display()
                ))
            })?;
        }
        return Err(error);
    }
    if existed {
        if let Err(error) = fs::remove_dir_all(&backup) {
            eprintln!(
                "Unable to remove installation backup {}: {error}",
                backup.display()
            );
        }
    }
    writeln_progress(&format!(
        "Installed {} at {}",
        bundle.name,
        target.display()
    ))
}

fn writeln_progress(message: &str) -> io::Result<()> {
    use std::io::Write;
    writeln!(io::stdout(), "{message}")
}
