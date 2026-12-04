//! Runtime locations and availability presented to the UI.

use std::io;
use std::path::{Path, PathBuf};

use serde::Serialize;
use std::collections::BTreeMap;

#[derive(Serialize)]
pub struct Layout {
    runtime_directory: PathBuf,
    model_directory: PathBuf,
    installed_model_directory: Option<PathBuf>,
    directory: PathBuf,
    executable: PathBuf,
    missing: Vec<PathBuf>,
    available: bool,
    install_instruction: String,
}

#[derive(Serialize)]
pub struct Snapshot {
    layouts: BTreeMap<&'static str, Layout>,
    inventory: crate::component_install::Inventory,
}

pub fn snapshot(application: &Path) -> io::Result<Snapshot> {
    let mut layouts = BTreeMap::new();
    for engine in [
        "waifu2x-ncnn-vulkan",
        "srmd-ncnn-vulkan",
        "realsr-ncnn-vulkan",
        "realesrgan-ncnn-vulkan",
        "realcugan-ncnn-vulkan",
    ] {
        layouts.insert(engine, layout(application, engine, None)?);
    }
    let base = layouts
        .get("waifu2x-ncnn-vulkan")
        .ok_or_else(|| io::Error::other("runtime layout unavailable"))?;
    let inventory =
        crate::component_install::inventory(&base.runtime_directory, &base.model_directory);
    Ok(Snapshot { layouts, inventory })
}

pub fn layout(application: &Path, engine: &str, model: Option<&str>) -> io::Result<Layout> {
    if application.as_os_str().is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "empty application directory",
        ));
    }
    let known = [
        "waifu2x-ncnn-vulkan",
        "srmd-ncnn-vulkan",
        "realsr-ncnn-vulkan",
        "realesrgan-ncnn-vulkan",
        "realcugan-ncnn-vulkan",
    ];
    if !known.contains(&engine) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "unknown runtime engine",
        ));
    }
    if let Some(model) = model.filter(|value| !value.is_empty()) {
        if Path::new(model)
            .components()
            .any(|part| !matches!(part, std::path::Component::Normal(_)))
        {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid model path",
            ));
        }
    }
    #[cfg(target_os = "linux")]
    let runtime_directory = crate::runtime::runtime_root(application);
    #[cfg(not(target_os = "linux"))]
    let runtime_directory = application.join("dependencies/distributable");
    let model_directory = std::env::var_os("IMAGE2X_PROPRIETARY_MODEL_ROOT")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| application.join("dependencies/non-free"));
    let installed_model_directory = crate::manifest::proprietary_model_roots(application)
        .into_iter()
        .find(|root| root.join("realesrgan-ncnn-vulkan/models").is_dir());
    #[cfg(target_os = "linux")]
    let directory = runtime_directory.join(engine);
    #[cfg(not(target_os = "linux"))]
    let directory = application.join(engine);
    let executable_name = if cfg!(target_os = "linux") || engine != "waifu2x-ncnn-vulkan" {
        engine
    } else {
        "waifu2x-ncnn-vulkan_waifu2xEX.exe"
    };
    let executable = directory.join(executable_name);
    let mut missing = Vec::new();
    if !directory.is_dir() {
        missing.push(directory.clone());
    }
    if !executable.is_file() || !crate::runtime::is_executable(&executable) {
        missing.push(executable.clone());
    }
    let defaults: &[&str] = match engine {
        "waifu2x-ncnn-vulkan" => &[
            "models-cunet",
            "models-upconv_7_anime_style_art_rgb",
            "models-upconv_7_photo",
        ],
        "srmd-ncnn-vulkan" => &["models-srmd"],
        "realsr-ncnn-vulkan" => &["models-DF2K", "models-DF2K_JPEG"],
        "realesrgan-ncnn-vulkan" => &["models"],
        "realcugan-ncnn-vulkan" => &["models-se", "models-pro", "models-nose"],
        _ => {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "unknown runtime engine",
            ))
        }
    };
    let selected = model
        .filter(|value| !value.is_empty())
        .map(|value| vec![value])
        .unwrap_or_else(|| defaults.to_vec());
    for model in selected {
        let path = directory.join(model);
        let param = directory.join(format!("{model}.param"));
        let bin = directory.join(format!("{model}.bin"));
        if !path.is_dir() && !(param.is_file() && bin.is_file()) {
            missing.push(path);
        }
    }
    Ok(Layout {
        runtime_directory,
        model_directory,
        installed_model_directory,
        directory,
        executable,
        available: missing.is_empty(),
        missing,
        install_instruction: format!(
            "./scripts/install_linux_runtime.sh '{}'",
            application.to_string_lossy().replace('\'', "'\\''")
        ),
    })
}

/// Configure Flatpak roots before the server starts any worker threads.
pub fn configure_flatpak(app_data: Option<&Path>) -> io::Result<()> {
    #[cfg(target_os = "linux")]
    if std::env::var_os("FLATPAK_ID").is_some() {
        let configured = |name| std::env::var_os(name).is_some_and(|value| !value.is_empty());
        if configured("IMAGE2X_RUNTIME_DIRECTORY") && configured("IMAGE2X_PROPRIETARY_MODEL_ROOT") {
            return Ok(());
        }
        let data = app_data
            .filter(|path| !path.as_os_str().is_empty())
            .ok_or_else(|| {
                io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "Flatpak application data directory is unavailable",
                )
            })?;
        for (name, path) in [
            (
                "IMAGE2X_RUNTIME_DIRECTORY",
                data.join("dependencies/distributable"),
            ),
            (
                "IMAGE2X_PROPRIETARY_MODEL_ROOT",
                data.join("dependencies/non-free"),
            ),
        ] {
            if std::env::var_os(name).is_none_or(|value| value.is_empty()) {
                std::env::set_var(name, path);
            }
        }
    }
    #[cfg(not(target_os = "linux"))]
    let _ = app_data;
    Ok(())
}
