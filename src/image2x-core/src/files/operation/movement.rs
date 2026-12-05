//! Output publication and frame-folder movement.

use std::fs::{self, OpenOptions};
use std::io::{self, ErrorKind};
use std::path::Path;

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

#[derive(Debug, Deserialize, Serialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum Movement {
    ReplaceOriginal {
        original: String,
        output: String,
        trash: bool,
    },
    FinishImage {
        original: String,
        output: String,
        delete_original: bool,
        replace_original: bool,
        trash_original: bool,
        trash_replaced: bool,
        output_directory: Option<String>,
        keep_name: bool,
        keep_parent: bool,
        overwrite: bool,
    },
    ReplaceDirectory {
        source: String,
        destination: String,
    },
    Output {
        output: String,
        source: String,
        directory: String,
        keep_name: bool,
        keep_parent: bool,
        overwrite: bool,
    },
    MergeFrames {
        sources: Vec<String>,
        destination: String,
        strip_extra_extensions: bool,
        remove_sources: bool,
    },
}

pub fn execute(operation: Movement) -> io::Result<Value> {
    match operation {
        Movement::ReplaceOriginal {
            original,
            output,
            trash,
        } => {
            let naming = crate::files::naming::replacement_name(&original, &output)?;
            let target = naming["path"]
                .as_str()
                .ok_or_else(|| io::Error::other("invalid replacement name"))?;
            let recovery =
                crate::files::operation::replace::replace(&original, &output, target, trash)?;
            Ok(json!({"recovery": recovery}))
        }
        Movement::FinishImage { .. } => Err(io::Error::other(
            "image outcome requires the durable file operation boundary",
        )),
        Movement::ReplaceDirectory {
            source,
            destination,
        } => {
            crate::files::operation::swap::replace(checked(&source)?, checked(&destination)?)?;
            Ok(json!({}))
        }
        Movement::Output {
            output,
            source,
            directory,
            keep_name,
            keep_parent,
            overwrite,
        } => {
            let output = checked(&output)?;
            let source = checked(&source)?;
            let mut folder = checked(&directory)?.to_path_buf();
            if keep_parent {
                if let Some(name) = source.parent().and_then(Path::file_name) {
                    folder.push(name.to_string_lossy().replace(':', " Drive"));
                    fs::create_dir_all(&folder)?;
                }
            }
            let name = filename(output)?;
            let target_name = if keep_name {
                let source_name = filename(source)?;
                let base = source_name.rsplit_once('.').map_or("", |(base, _)| base);
                let extension = name.rsplit_once('.').map_or("", |(_, ext)| ext);
                format!("{base}.{extension}")
            } else {
                name.to_owned()
            };
            let mut target = folder.join(&target_name);
            if overwrite {
                move_file(output, &target, true)?;
            } else {
                let (base, extension) = target_name.rsplit_once('.').unwrap_or(("", ""));
                let mut suffix = 0u64;
                loop {
                    match move_file(output, &target, false) {
                        Ok(()) => break,
                        Err(error) if error.kind() == ErrorKind::AlreadyExists => {
                            suffix = suffix.checked_add(1).ok_or_else(|| {
                                io::Error::other("output collision suffix overflow")
                            })?;
                            target = folder.join(format!("{base}_{suffix}.{extension}"));
                        }
                        Err(error) => return Err(error),
                    }
                }
            }
            Ok(json!({"path": target.to_string_lossy()}))
        }
        Movement::MergeFrames {
            sources,
            destination,
            strip_extra_extensions,
            remove_sources,
        } => {
            let destination = checked(&destination)?;
            if !destination.is_dir() {
                return Err(io::Error::new(
                    ErrorKind::NotFound,
                    "destination directory is missing",
                ));
            }
            let mut moves = Vec::new();
            let mut source_dirs = Vec::new();
            for source in &sources {
                let source = checked(source)?;
                match fs::metadata(source) {
                    Ok(_) => {}
                    Err(error)
                        if error.kind() == ErrorKind::NotFound && !strip_extra_extensions =>
                    {
                        continue;
                    }
                    Err(error) => return Err(error),
                }
                let canonical_source = fs::canonicalize(source)?;
                let canonical_destination = fs::canonicalize(destination)?;
                if canonical_destination.starts_with(&canonical_source) {
                    return Err(io::Error::new(
                        ErrorKind::InvalidInput,
                        "frame directories overlap",
                    ));
                }
                let mut entries = fs::read_dir(source)?.collect::<io::Result<Vec<_>>>()?;
                entries.sort_by_key(|entry| entry.file_name());
                for entry in entries {
                    if entry.file_name().to_string_lossy().starts_with('.')
                        || !entry.file_type()?.is_file()
                        || entry.metadata()?.permissions().readonly()
                    {
                        continue;
                    }
                    let path = entry.path();
                    let mut name = filename(&path)?.to_owned();
                    if strip_extra_extensions {
                        while name.matches('.').count() > 1 {
                            name.truncate(
                                name.rfind('.')
                                    .ok_or_else(|| io::Error::other("invalid frame name"))?,
                            );
                        }
                    }
                    moves.push((path, destination.join(name)));
                }
                if remove_sources {
                    source_dirs.push(source.to_owned());
                }
            }
            if strip_extra_extensions && moves.is_empty() {
                return Err(io::Error::new(
                    ErrorKind::InvalidData,
                    "no scaled frames to move",
                ));
            }
            if !moves.is_empty() {
                crate::engines::frame::pass::transfer::replace(destination, &moves)?;
            }
            for source in source_dirs {
                // Never discard entries that were not moved.
                fs::remove_dir(source)?;
            }
            Ok(json!({}))
        }
    }
}

fn checked(path: &str) -> io::Result<&Path> {
    if path.is_empty() {
        return Err(io::Error::new(ErrorKind::InvalidInput, "empty path"));
    }
    Ok(Path::new(path))
}

fn filename(path: &Path) -> io::Result<&str> {
    path.file_name()
        .and_then(|name| name.to_str())
        .ok_or_else(|| io::Error::new(ErrorKind::InvalidInput, "invalid file name"))
}

fn move_file(source: &Path, target: &Path, overwrite: bool) -> io::Result<()> {
    if !fs::metadata(source)?.is_file() {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "source is not a file",
        ));
    }
    if target.exists() && fs::canonicalize(source)? == fs::canonicalize(target)? {
        return if overwrite {
            Ok(())
        } else {
            Err(ErrorKind::AlreadyExists.into())
        };
    }
    if overwrite {
        match fs::rename(source, target) {
            Ok(()) => return Ok(()),
            Err(error) if error.kind() == ErrorKind::CrossesDevices => {}
            Err(error) => return Err(error),
        }
        crate::files::service::persist(target, source)?;
        return fs::remove_file(source).map_err(|error| {
            io::Error::other(format!(
                "output copied to {}; source retained at {}: {error}",
                target.display(),
                source.display()
            ))
        });
    }
    match fs::hard_link(source, target) {
        Ok(()) => {
            return fs::remove_file(source).map_err(|error| {
                io::Error::other(format!(
                    "output linked at {}; source retained at {}: {error}",
                    target.display(),
                    source.display()
                ))
            })
        }
        Err(error) if error.kind() == ErrorKind::AlreadyExists => return Err(error),
        Err(_) => {}
    }
    let mut input = fs::File::open(source)?;
    let mut output = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(target)?;
    let result = io::copy(&mut input, &mut output)
        .and_then(|_| output.set_permissions(input.metadata()?.permissions()))
        .and_then(|_| output.sync_all());
    drop(output);
    if let Err(error) = result {
        let _ = fs::remove_file(target);
        return Err(error);
    }
    fs::remove_file(source).map_err(|error| {
        io::Error::other(format!(
            "output copied to {}; source retained at {}: {error}",
            target.display(),
            source.display()
        ))
    })
}
