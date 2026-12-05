// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

use std::path::{Path, PathBuf};

use serde::Serialize;

#[derive(Clone, Debug, Serialize)]
pub struct RuntimeRecord {
    pub engine: &'static str,
    pub directory: PathBuf,
    pub executable: PathBuf,
    pub missing: Vec<PathBuf>,
    pub available: bool,
}

pub(crate) struct RuntimeDefinition {
    pub(crate) engine: &'static str,
    pub(crate) executable: &'static str,
    pub(crate) models: &'static [&'static str],
}

const RUNTIMES: &[RuntimeDefinition] = &[
    // Directory sentinels shared by pair-input probes and typed folder jobs.
    // Inventory is filesystem availability, not proof of runtime compatibility.
    RuntimeDefinition {
        engine: "cain-ncnn-vulkan",
        executable: "cain-ncnn-vulkan",
        models: &["cain"],
    },
    RuntimeDefinition {
        engine: "dain-ncnn-vulkan",
        executable: "dain-ncnn-vulkan",
        models: &["best"],
    },
    RuntimeDefinition {
        engine: "rife-ncnn-vulkan",
        executable: "rife-ncnn-vulkan",
        models: &["rife-v4.6"],
    },
    RuntimeDefinition {
        engine: "ifrnet-ncnn-vulkan",
        executable: "ifrnet-ncnn-vulkan",
        models: &["IFRNet_Vimeo90K"],
    },
    RuntimeDefinition {
        engine: "anime4k",
        executable: "Anime4KCPP_CLI",
        models: &[],
    },
    RuntimeDefinition {
        engine: "waifu2x-converter",
        executable: "waifu2x-converter-cpp",
        models: &["models_rgb"],
    },
    RuntimeDefinition {
        engine: "waifu2x-ncnn-vulkan",
        executable: "waifu2x-ncnn-vulkan",
        models: &[
            "models-cunet",
            "models-upconv_7_anime_style_art_rgb",
            "models-upconv_7_photo",
        ],
    },
    RuntimeDefinition {
        engine: "srmd-ncnn-vulkan",
        executable: "srmd-ncnn-vulkan",
        models: &["models-srmd"],
    },
    RuntimeDefinition {
        engine: "srmd-cuda",
        executable: "sr-cuda",
        models: &["model"],
    },
    RuntimeDefinition {
        engine: "waifu2x-caffe",
        executable: "waifu2x-caffe",
        models: &["models"],
    },
    RuntimeDefinition {
        engine: "realsr-ncnn-vulkan",
        executable: "realsr-ncnn-vulkan",
        models: &["models-DF2K", "models-DF2K_JPEG"],
    },
    RuntimeDefinition {
        engine: "realesrgan-ncnn-vulkan",
        executable: "realesrgan-ncnn-vulkan",
        models: &["models"],
    },
    RuntimeDefinition {
        engine: "realcugan-ncnn-vulkan",
        executable: "realcugan-ncnn-vulkan",
        models: &["models-se", "models-pro", "models-nose"],
    },
];

pub(crate) fn definition(engine: &str) -> Option<&'static RuntimeDefinition> {
    RUNTIMES
        .iter()
        .find(|definition| definition.engine == engine)
}

pub(crate) fn executable(directory: &Path, definition: &RuntimeDefinition) -> PathBuf {
    let native = directory.join(definition.executable);
    if definition.engine != "srmd-cuda" || (native.is_file() && is_executable(&native)) {
        return native;
    }
    if std::env::var_os("WSL_INTEROP").is_some() {
        for name in ["srmd-cuda-GTX-W2xEX.exe", "srmd-cuda-RTX-W2xEX.exe"] {
            let candidate = directory.join("windows").join(name);
            if candidate.is_file() && is_executable(&candidate) {
                return candidate;
            }
        }
    }
    native
}

pub(crate) fn model_available(directory: &Path, model: &str, allow_pair: bool) -> bool {
    directory.join(model).is_dir()
        || (allow_pair
            && directory.join(format!("{model}.param")).is_file()
            && directory.join(format!("{model}.bin")).is_file())
}

/// Discover the selected interpolation executable and model without sentinel models.
pub(crate) fn interpolation_available(application: &Path, engine: &str, model: &str) -> Result<(), String> {
    use std::path::Component;
    let networks: &[&str] = match engine {
        "rife-ncnn-vulkan" if model.starts_with("rife-v4") => &["flownet"],
        "rife-ncnn-vulkan" => &["flownet", "contextnet", "fusionnet"],
        "cain-ncnn-vulkan" if model == "cain" => &["cain"],
        "dain-ncnn-vulkan" if model == "best" => &["ctxnet", "depthnet", "flownet", "interpolation"],
        "ifrnet-ncnn-vulkan" => &[],
        _ => return Err("unsupported interpolation engine or model".into()),
    };
    let mut components = Path::new(model).components();
    if !matches!(components.next(), Some(Component::Normal(_))) || components.next().is_some() {
        return Err("interpolation model must be a directory name".into());
    }
    let directory = std::fs::canonicalize(runtime_root(application).join(engine))
        .map_err(|error| format!("interpolation runtime is unavailable: {error}"))?;
    let executable = directory.join(engine);
    if !executable.is_file() || !is_executable(&executable) {
        return Err(format!("interpolation executable is unavailable: {}", executable.display()));
    }
    let model_path = std::fs::canonicalize(directory.join(model))
        .map_err(|error| format!("interpolation model is unavailable: {error}"))?;
    if !model_path.is_dir() || !model_path.starts_with(&directory)
        || std::fs::read_dir(&model_path).map_err(|error| error.to_string())?.next().is_none()
    {
        return Err("interpolation model directory is empty or outside the runtime".into());
    }
    for network in networks {
        for extension in ["param", "bin"] {
            let file = model_path.join(format!("{network}.{extension}"));
            let canonical = std::fs::canonicalize(&file)
                .map_err(|error| format!("interpolation model file is unavailable: {}: {error}", file.display()))?;
            let metadata = std::fs::metadata(&canonical).map_err(|error| error.to_string())?;
            if !canonical.starts_with(&model_path) || !metadata.is_file() || metadata.len() == 0 {
                return Err(format!("interpolation model file is empty or outside model: {}", file.display()));
            }
        }
    }
    Ok(())
}

pub fn runtime_root(application_directory: &Path) -> PathBuf {
    if let Ok(configured) = std::env::var("IMAGE2X_RUNTIME_DIRECTORY") {
        if !configured.is_empty() {
            return PathBuf::from(configured);
        }
    }
    application_directory
        .join("dependencies")
        .join("distributable")
}

pub fn runtime_records(application_directory: &Path) -> Vec<RuntimeRecord> {
    let runtime_root = runtime_root(application_directory);
    runtime_records_from_root(&runtime_root)
}

pub(crate) fn runtime_records_from_root(runtime_root: &Path) -> Vec<RuntimeRecord> {
    RUNTIMES
        .iter()
        .map(|definition| {
            let directory = runtime_root.join(definition.engine);
            let executable = executable(&directory, definition);
            let mut missing = Vec::new();
            if !directory.is_dir() {
                missing.push(directory.clone());
            }
            if !executable.is_file() || !is_executable(&executable) {
                missing.push(executable.clone());
            }
            #[cfg(target_os = "linux")]
            if let Some(library) = match definition.engine {
                "anime4k" => Some("libAnime4KCPPCore.so"),
                "waifu2x-converter" => Some("libw2xc.so"),
                _ => None,
            } {
                let library = directory.join(library);
                if !library.is_file() { missing.push(library); }
            }
            for model in definition.models {
                let model_path = directory.join(model);
                // CAIN/DAIN detection passes -m to these sentinel directories,
                // not to a flat param/bin basename used by some still engines.
                let allow_pair =
                    !matches!(definition.engine, "cain-ncnn-vulkan" | "dain-ncnn-vulkan");
                if !model_available(&directory, model, allow_pair) {
                    missing.push(model_path);
                }
            }
            RuntimeRecord {
                engine: definition.engine,
                directory,
                executable,
                available: missing.is_empty(),
                missing,
            }
        })
        .collect()
}

#[cfg(unix)]
pub(crate) fn is_executable(path: &Path) -> bool {
    use std::os::unix::fs::PermissionsExt;

    std::fs::metadata(path)
        .map(|metadata| metadata.permissions().mode() & 0o111 != 0)
        .unwrap_or(false)
}

#[cfg(not(unix))]
pub(crate) fn is_executable(path: &Path) -> bool {
    path.is_file()
}

#[cfg(test)]
mod tests {
    use super::runtime_records;
    use std::path::Path;

    #[test]
    fn missing_application_reports_all_public_runtimes() {
        let records = runtime_records(Path::new("/does/not/exist/image2x"));
        assert_eq!(records.len(), 13);
        assert!(records.iter().all(|record| !record.available));
    }
}
