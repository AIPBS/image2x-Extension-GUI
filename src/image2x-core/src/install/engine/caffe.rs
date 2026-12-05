//! Optional source build of the MIT Linux Caffe engine.
use std::ffi::OsStr;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use crate::install::staging::{run, Workspace};

fn copy_bundled(source: &Path, destination: &Path, root: &Path) -> io::Result<()> {
    fs::create_dir_all(destination)?;
    for entry in fs::read_dir(source)? {
        let entry = entry?;
        let source = entry.path();
        let target = destination.join(entry.file_name());
        let metadata = fs::symlink_metadata(&source)?;
        if metadata.file_type().is_symlink() {
            let resolved = fs::canonicalize(&source)?;
            if !resolved.starts_with(root) || !resolved.is_file() {
                return Err(io::Error::other(format!(
                    "invalid bundled Caffe link: {}",
                    source.display()
                )));
            }
            fs::copy(&resolved, &target)?;
            fs::set_permissions(&target, fs::metadata(&resolved)?.permissions())?;
        } else if metadata.is_dir() {
            copy_bundled(&source, &target, root)?;
        } else if metadata.is_file() {
            fs::copy(&source, &target)?;
            fs::set_permissions(&target, metadata.permissions())?;
        } else {
            return Err(io::Error::other("unsupported bundled Caffe file"));
        }
    }
    Ok(())
}

fn has_tool(name: &str) -> bool {
    std::env::var_os("PATH").is_some_and(|path| {
        std::env::split_paths(&path).any(|directory| {
            let executable = directory.join(name);
            executable.is_file() && crate::runtime::is_executable(&executable)
        })
    })
}

fn git(args: &[&OsStr]) -> io::Result<()> {
    run("git", args)
}

fn build(runtime: &Path, work: &Workspace) -> io::Result<()> {
    let root = fs::canonicalize(work.path())?;
    let source = root.join("caffe-source");
    let caffe = source.join("caffe");
    let build = root.join("caffe-build");
    let package = root.join("caffe-package");
    let recipe = root.join("caffe-package.cmake");
    git(&[
        OsStr::new("clone"),
        OsStr::new("--no-checkout"),
        OsStr::new("https://github.com/Gin-no-kami/waifu2x-caffe.git"),
        source.as_os_str(),
    ])?;
    git(&[
        OsStr::new("-C"),
        source.as_os_str(),
        OsStr::new("checkout"),
        OsStr::new("--detach"),
        OsStr::new("b0999bfbc875f56cab993fbdc90056f27555dea9"),
    ])?;
    git(&[
        OsStr::new("-C"),
        source.as_os_str(),
        OsStr::new("submodule"),
        OsStr::new("update"),
        OsStr::new("--init"),
        OsStr::new("--recursive"),
        OsStr::new("--"),
        OsStr::new("rapidjson"),
        OsStr::new("stb"),
        OsStr::new("msgpack-c"),
    ])?;
    git(&[
        OsStr::new("clone"),
        OsStr::new("--no-checkout"),
        OsStr::new("https://github.com/Gin-no-kami/caffe.git"),
        caffe.as_os_str(),
    ])?;
    git(&[
        OsStr::new("-C"),
        caffe.as_os_str(),
        OsStr::new("checkout"),
        OsStr::new("--detach"),
        OsStr::new("94e8bd5e55ab9456b955c40320877a80c2b6b0c3"),
    ])?;
    fs::write(
        &recipe,
        include_str!("../../../../../flatpak/caffe/package.cmake"),
    )?;
    fs::write(
        root.join("tclap-COPYING"),
        include_str!("../../../../../flatpak/caffe/tclap-COPYING"),
    )?;
    let source_arg = format!("-DSOURCE={}", source.display());
    let build_arg = format!("-DBUILD={}", build.display());
    let destination_arg = format!("-DDESTINATION={}", package.display());
    run(
        "cmake",
        &[
            OsStr::new(&source_arg),
            OsStr::new(&build_arg),
            OsStr::new(&destination_arg),
            OsStr::new("-P"),
            recipe.as_os_str(),
        ],
    )?;
    crate::image::publication::rename::no_replace(&package, &runtime.join("waifu2x-caffe"))
}

/// Never replace a manually installed engine; other engines remain usable if this optional build fails.
pub(crate) fn optional(runtime: &Path, work: &Workspace) -> io::Result<()> {
    let target = runtime.join("waifu2x-caffe");
    match fs::symlink_metadata(&target) {
        Ok(_) => {
            println!("IMAGE2X_CAFFE skipped Existing Caffe path was preserved; it may be incomplete. Run the compatibility test to check it.");
            return Ok(());
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => return Err(error),
    }
    let flatpak = std::env::var_os("FLATPAK_ID").is_some();
    let bundled = if flatpak {
        Some(PathBuf::from("/app/share/image2x/waifu2x-caffe"))
    } else {
        std::env::current_exe().ok().and_then(|path| {
            path.parent()
                .map(|dir| dir.join("dependencies/distributable/waifu2x-caffe"))
        })
    };
    if let Some(bundled) = bundled.filter(|path| {
        path.join("waifu2x-caffe").is_file()
            && path.join("models").is_dir()
            && path.join("LICENSE").is_file()
    }) {
        let root = fs::canonicalize(&bundled)?;
        let staged = work.path().join("caffe-bundled");
        match copy_bundled(&bundled, &staged, &root)
            .and_then(|()| crate::image::publication::rename::no_replace(&staged, &target)) {
            Ok(()) => println!("IMAGE2X_CAFFE installed Caffe files installed. Run the compatibility test to check loadability and device support."),
            Err(error) => {
                println!("IMAGE2X_CAFFE failed Caffe installation failed: {}. Other engines remain available.", error.to_string().replace(['\r', '\n'], " "));
                return Err(error);
            }
        }
        return Ok(());
    }
    if flatpak {
        println!("IMAGE2X_CAFFE skipped This Flatpak release has no prebuilt Caffe runtime. A release build with the Caffe toolchain is required.");
        return Ok(());
    }
    let nvcc = has_tool("nvcc")
        || ["CUDA_HOME", "CUDA_PATH", "CUDAToolkit_ROOT"]
            .into_iter()
            .filter_map(std::env::var_os)
            .map(PathBuf::from)
            .chain(std::iter::once(PathBuf::from("/usr/local/cuda")))
            .any(|path| {
                let executable = path.join("bin/nvcc");
                executable.is_file() && crate::runtime::is_executable(&executable)
            });
    if !nvcc || !has_tool("git") || !has_tool("cmake") {
        println!("IMAGE2X_CAFFE skipped Caffe build requires git, cmake, CUDA, cuDNN and Caffe build dependencies.");
        return Ok(());
    }
    println!("Building optional Caffe runtime from upstream source; CUDA and cuDNN remain system dependencies.");
    match build(runtime, work) {
        Ok(()) => println!("IMAGE2X_CAFFE installed Caffe files installed. Run the compatibility test to check loadability and device support."),
        Err(error) => {
            println!("IMAGE2X_CAFFE failed Caffe build failed: {}. Other engines remain available.", error.to_string().replace(['\r', '\n'], " "));
            return Err(error);
        }
    }
    Ok(())
}
