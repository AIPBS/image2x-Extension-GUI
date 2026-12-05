//! Runtime locations and availability presented to the UI.

use std::io;
use std::path::{Path, PathBuf};

use serde::Serialize;
use std::collections::{BTreeMap, BTreeSet};

#[derive(Serialize)]
pub struct Layout {
    runtime_directory: PathBuf,
    model_directory: PathBuf,
    installed_model_directory: Option<PathBuf>,
    pub(crate) directory: PathBuf,
    executable: PathBuf,
    missing: Vec<PathBuf>,
    available: bool,
    pub(crate) install_instruction: String,
}

#[derive(Serialize)]
pub struct Snapshot {
    required_layouts: &'static [&'static str],
    layouts: BTreeMap<&'static str, Layout>,
    choices: BTreeMap<String, &'static str>,
    inventory: crate::install::component::Inventory,
}

// Stable UI choice values are resolved to engine IDs by the core.
const UI_ENGINES: [&str; 5] = [
    "waifu2x-ncnn-vulkan",
    "srmd-ncnn-vulkan",
    "realsr-ncnn-vulkan",
    "realesrgan-ncnn-vulkan",
    "realcugan-ncnn-vulkan",
];

pub fn engine_for_choice(choice: u8) -> io::Result<&'static str> {
    UI_ENGINES
        .get(usize::from(choice))
        .copied()
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "unknown runtime choice"))
}

pub fn snapshot(application: &Path) -> io::Result<Snapshot> {
    let mut layouts = BTreeMap::new();
    let mut choices = BTreeMap::new();
    for (choice, engine) in UI_ENGINES.into_iter().enumerate() {
        layouts.insert(engine, layout(application, engine, None)?);
        choices.insert(choice.to_string(), engine);
    }
    for engine in ["waifu2x-caffe", "srmd-cuda", "anime4k", "waifu2x-converter"] {
        layouts.insert(engine, layout(application, engine, None)?);
    }
    let base = layouts
        .get("waifu2x-ncnn-vulkan")
        .ok_or_else(|| io::Error::other("runtime layout unavailable"))?;
    let inventory =
        crate::install::component::inventory(&base.runtime_directory, &base.model_directory);
    Ok(Snapshot {
        required_layouts: &UI_ENGINES,
        layouts,
        choices,
        inventory,
    })
}

/// Check that a snapshot really covers every engine the UI will select.
///
/// The types already guarantee the field shapes; this guards the relationships
/// between the layout set, the required list and the choice table.
pub fn validate_snapshot(snapshot: &Snapshot) -> io::Result<()> {
    if snapshot.required_layouts.is_empty() {
        return Err(io::Error::other("runtime snapshot has no required layouts"));
    }
    let mut required = BTreeSet::new();
    for engine in snapshot.required_layouts {
        if engine.is_empty() || !required.insert(*engine) {
            return Err(io::Error::other("runtime snapshot lists an invalid engine"));
        }
        if !snapshot.layouts.contains_key(engine) {
            return Err(io::Error::other(format!(
                "runtime snapshot is missing the {engine} layout"
            )));
        }
    }
    if snapshot.choices.len() != snapshot.required_layouts.len() {
        return Err(io::Error::other(
            "runtime snapshot choices do not match the required layouts",
        ));
    }
    let mut mapped = BTreeSet::new();
    for (choice, engine) in &snapshot.choices {
        let canonical = choice.parse::<usize>().ok().map(|index| index.to_string());
        if canonical.as_deref() != Some(choice.as_str()) {
            return Err(io::Error::other("runtime snapshot choice is not an index"));
        }
        if !required.contains(engine) || !mapped.insert(*engine) {
            return Err(io::Error::other("runtime snapshot choice is invalid"));
        }
    }
    Ok(())
}

pub fn layout(application: &Path, engine: &str, model: Option<&str>) -> io::Result<Layout> {
    if application.as_os_str().is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "empty application directory",
        ));
    }
    if !UI_ENGINES.contains(&engine)
        && !matches!(
            engine,
            "waifu2x-caffe" | "srmd-cuda" | "anime4k" | "waifu2x-converter"
        )
    {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "unknown runtime engine",
        ));
    }
    let definition = crate::runtime::definition(engine)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "unknown runtime engine"))?;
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
    let runtime_directory = crate::runtime::runtime_root(application);
    let model_directory = std::env::var_os("IMAGE2X_PROPRIETARY_MODEL_ROOT")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| application.join("dependencies/non-free"));
    let installed_model_directory = crate::runtime::manifest::proprietary_model_roots(application)
        .into_iter()
        .find(|root| root.join("realesrgan-ncnn-vulkan/models").is_dir());
    let directory = runtime_directory.join(engine);
    let executable_name = definition.executable;
    let executable = directory.join(executable_name);
    let mut missing = Vec::new();
    if !directory.is_dir() {
        missing.push(directory.clone());
    }
    if !executable.is_file() || !crate::runtime::is_executable(&executable) {
        missing.push(executable.clone());
    }
    if let Some(library) = match engine {
        "anime4k" => Some("libAnime4KCPPCore.so"),
        "waifu2x-converter" => Some("libw2xc.so"),
        _ => None,
    } {
        let library = directory.join(library);
        if !library.is_file() {
            missing.push(library);
        }
    }
    let selected = model
        .filter(|value| !value.is_empty())
        .map(|value| vec![value])
        .unwrap_or_else(|| definition.models.to_vec());
    for model in selected {
        let path = directory.join(model);
        if !crate::runtime::model_available(&directory, model, true) {
            missing.push(path);
        }
    }
    let install_instruction = match engine {
            "waifu2x-caffe" => "Install the optional Caffe runtime from the component panel. CUDA and cuDNN libraries must be available separately.".into(),
            "srmd-cuda" => format!("Place your independently obtained Linux sr-cuda executable at {} and its model files under {}. Refresh engine availability after placement.",
                directory.join("sr-cuda").display(), directory.join("model").display()),
            _ if std::env::var_os("FLATPAK_ID").is_some() =>
                "Use the component installer in the application.".into(),
            _ => {
                let quote = |path: &Path| format!("'{}'", path.to_string_lossy().replace('\'', "'\\''"));
                format!("{} --install-components distributable --application-directory {} --runtime-directory {} --model-directory {}",
                    quote(&application.join("image2x-core")), quote(application),
                    quote(&runtime_directory), quote(&model_directory))
            }
        };
    Ok(Layout {
        runtime_directory,
        model_directory,
        installed_model_directory,
        directory,
        executable,
        available: missing.is_empty(),
        missing,
        install_instruction,
    })
}

/// Configure Flatpak roots before the server starts any worker threads.
pub fn configure_flatpak(app_data: Option<&Path>) -> io::Result<()> {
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
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{layout, validate_snapshot, Snapshot, UI_ENGINES};
    use std::collections::BTreeMap;
    use std::path::Path;

    fn snapshot() -> Snapshot {
        let application = Path::new("/nonexistent-image2x-application");
        let mut layouts = BTreeMap::new();
        let mut choices = BTreeMap::new();
        for (choice, engine) in UI_ENGINES.into_iter().enumerate() {
            layouts.insert(engine, layout(application, engine, None).expect("layout"));
            choices.insert(choice.to_string(), engine);
        }
        Snapshot {
            required_layouts: &UI_ENGINES,
            layouts,
            choices,
            inventory: crate::install::component::Inventory {
                missing_distributable: false,
                missing_proprietary: false,
                download_required: false,
            },
        }
    }

    #[test]
    fn complete_snapshot_passes_validation() {
        validate_snapshot(&snapshot()).expect("complete snapshot");
    }

    #[test]
    fn a_missing_required_layout_is_rejected() {
        let mut broken = snapshot();
        broken.layouts.remove("srmd-ncnn-vulkan");
        assert!(validate_snapshot(&broken).is_err());
    }

    #[test]
    fn a_choice_outside_the_required_set_is_rejected() {
        let mut broken = snapshot();
        broken.choices.insert("0".to_owned(), "anime4k");
        assert!(validate_snapshot(&broken).is_err());
    }

    #[test]
    fn a_duplicate_choice_target_is_rejected() {
        let mut broken = snapshot();
        broken.choices.insert("1".to_owned(), "waifu2x-ncnn-vulkan");
        assert!(validate_snapshot(&broken).is_err());
    }
}
