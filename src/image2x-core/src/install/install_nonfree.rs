//! Fetch proprietary models from the upstream release without redistributing them.

use std::ffi::OsStr;
use std::fs::{self, File};
use std::io;
use std::path::{Component, Path, PathBuf};

use crate::install::installer_support::{capture, command, download, verify, Workspace};

pub fn install(models: &Path) -> io::Result<()> {
    fs::create_dir_all(models)?;
    if fs::symlink_metadata(models)?.file_type().is_symlink() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "model destination is a symbolic link",
        ));
    }
    let mut stage = Workspace::new(models)?;
    let repo = std::env::var("UPSTREAM_REPO")
        .unwrap_or_else(|_| "AaronFeng753/Waifu2x-Extension-GUI".to_owned());
    let (owner, repository) = repo.split_once('/').ok_or_else(|| {
        io::Error::new(io::ErrorKind::InvalidInput, "invalid upstream repository")
    })?;
    if !safe_part(owner) || !safe_part(repository) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid upstream repository",
        ));
    }
    let api = format!("https://api.github.com/repos/{repo}/releases/latest");
    let output = capture(
        "curl",
        &[
            OsStr::new("--fail"),
            OsStr::new("--silent"),
            OsStr::new("--show-error"),
            OsStr::new("--location"),
            OsStr::new("--proto"),
            OsStr::new("=https"),
            OsStr::new("--proto-redir"),
            OsStr::new("=https"),
            OsStr::new("--connect-timeout"),
            OsStr::new("30"),
            OsStr::new("--max-time"),
            OsStr::new("60"),
            OsStr::new("--user-agent"),
            OsStr::new("image2x"),
            OsStr::new("--"),
            OsStr::new(&api),
        ],
    )?;
    let release: serde_json::Value =
        serde_json::from_slice(&output.stdout).map_err(io::Error::other)?;
    let version = release
        .get("tag_name")
        .and_then(serde_json::Value::as_str)
        .filter(|value| safe_part(value))
        .ok_or_else(|| {
            io::Error::new(io::ErrorKind::InvalidData, "invalid upstream release tag")
        })?;
    let asset = format!("Waifu2x-Extension-GUI-{version}-Win64.7z");
    let checksum = release
        .get("assets")
        .and_then(serde_json::Value::as_array)
        .and_then(|assets| {
            assets.iter().find(|item| {
                item.get("name").and_then(serde_json::Value::as_str) == Some(asset.as_str())
            })
        })
        .and_then(|item| item.get("digest"))
        .and_then(serde_json::Value::as_str)
        .and_then(|digest| digest.strip_prefix("sha256:"))
        .filter(|digest| digest.len() == 64 && digest.bytes().all(|byte| byte.is_ascii_hexdigit()))
        .ok_or_else(|| {
            io::Error::new(
                io::ErrorKind::InvalidData,
                "upstream release has no SHA-256 for the selected archive",
            )
        })?;
    let url = format!("https://github.com/{repo}/releases/download/{version}/{asset}");
    let archive = stage.path().join(asset);
    download(&url, &archive)?;
    verify(&archive, &checksum.to_ascii_lowercase())?;
    let listing = capture(
        "7z",
        &[
            OsStr::new("l"),
            OsStr::new("-slt"),
            OsStr::new("-ba"),
            OsStr::new("-sccUTF-8"),
            OsStr::new("--"),
            archive.as_os_str(),
        ],
    )?;
    if listing.stdout.len() > 64 * 1024 * 1024 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "upstream archive listing is too large",
        ));
    }
    let listing = std::str::from_utf8(&listing.stdout).map_err(io::Error::other)?;
    let paths: Vec<&str> = listing
        .lines()
        .filter_map(|line| line.strip_prefix("Path = "))
        .collect();
    let mut files = Vec::new();
    for model in crate::runtime::manifest::PROPRIETARY_MODELS {
        for extension in ["bin", "param"] {
            let name = format!("{model}.{extension}");
            let suffix = format!("waifu2x-extension-gui/realesrgan-ncnn-vulkan/models/{name}");
            let matches: Vec<&str> = paths
                .iter()
                .copied()
                .filter(|entry| {
                    let normalized = entry.replace('\\', "/");
                    let path = Path::new(&normalized);
                    !normalized.chars().any(char::is_control)
                        && path
                            .components()
                            .all(|component| matches!(component, Component::Normal(_)))
                        && (normalized == suffix || normalized.ends_with(&format!("/{suffix}")))
                })
                .collect();
            if matches.len() > 1 {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidData,
                    format!("ambiguous archive entry: {name}"),
                ));
            }
            let Some(entry) = matches.first() else {
                eprintln!("NOT FOUND: {name}");
                continue;
            };
            let output_path = stage.path().join(&name);
            let file = File::create(&output_path)?;
            // Extract one exact member to a file descriptor, never an archive path.
            let status = command(
                "7z",
                &[
                    OsStr::new("x"),
                    OsStr::new("-so"),
                    OsStr::new("-spd"),
                    OsStr::new("-y"),
                    OsStr::new("--"),
                    archive.as_os_str(),
                    OsStr::new(entry),
                ],
            )
            .stdout(file)
            .status()?;
            if !status.success() || fs::metadata(&output_path)?.len() == 0 {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidData,
                    format!("unable to extract {name}"),
                ));
            }
            files.push(name);
        }
    }
    if files.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "upstream release contains no matching proprietary models",
        ));
    }
    let destination = safe_model_directory(models)?;
    let mut installed: Vec<(PathBuf, Option<PathBuf>)> = Vec::new();
    for (index, name) in files.iter().enumerate() {
        let target = destination.join(name);
        if fs::symlink_metadata(&target)
            .map(|metadata| !metadata.is_file())
            .unwrap_or(false)
        {
            rollback(&installed, &mut stage)?;
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                format!("invalid model destination: {}", target.display()),
            ));
        }
        let backup = if target.exists() {
            let backup = stage.path().join(format!("backup-{index}"));
            if let Err(error) = fs::rename(&target, &backup) {
                rollback(&installed, &mut stage)?;
                return Err(error);
            }
            Some(backup)
        } else {
            None
        };
        installed.push((target.clone(), backup));
        if let Err(error) = fs::rename(stage.path().join(name), &target) {
            rollback(&installed, &mut stage)?;
            return Err(error);
        }
    }
    eprintln!("Proprietary models are governed by the upstream release license; do not redistribute them.");
    Ok(())
}

fn rollback(installed: &[(PathBuf, Option<PathBuf>)], stage: &mut Workspace) -> io::Result<()> {
    for (target, backup) in installed.iter().rev() {
        if target.exists() {
            if let Err(error) = fs::remove_file(target) {
                stage.retain();
                return Err(io::Error::other(format!(
                    "rollback failed: {error}; backups retained at {}",
                    stage.path().display()
                )));
            }
        }
        if let Some(backup) = backup {
            if let Err(error) = fs::rename(backup, target) {
                stage.retain();
                return Err(io::Error::other(format!(
                    "rollback failed: {error}; backups retained at {}",
                    stage.path().display()
                )));
            }
        }
    }
    Ok(())
}

fn safe_model_directory(root: &Path) -> io::Result<PathBuf> {
    let mut path = root.to_path_buf();
    for component in ["realesrgan-ncnn-vulkan", "models"] {
        path.push(component);
        match fs::create_dir(&path) {
            Ok(()) => {}
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
            Err(error) => return Err(error),
        }
        let metadata = fs::symlink_metadata(&path)?;
        if !metadata.is_dir() || metadata.file_type().is_symlink() {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                format!("invalid destination directory: {}", path.display()),
            ));
        }
    }
    Ok(path)
}

fn safe_part(value: &str) -> bool {
    !value.is_empty()
        && value != "."
        && value != ".."
        && value
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.'))
}
