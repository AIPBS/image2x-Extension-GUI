//! Validate the produced file before deleting an original.
use std::fs::{self, File};
use std::io;
use std::path::Path;

pub(crate) fn remove(source: &Path, output: &Path, recovery: &Path) -> io::Result<()> {
    validate(source, output)?;
    // This link survives a crash between unlinking the source and recording
    // the outcome; the receipt owner removes it only after durable success.
    fs::hard_link(source, recovery)?;
    File::open(recovery)?.sync_all()?;
    File::open(
        recovery
            .parent()
            .ok_or_else(|| io::Error::other("missing recovery directory"))?,
    )?
    .sync_all()?;
    fs::remove_file(source).map_err(|error| {
        io::Error::other(format!(
            "source deletion failed: {error}; recovery retained at {}",
            recovery.display()
        ))
    })
}

pub(crate) fn validate(source: &Path, output: &Path) -> io::Result<()> {
    if !fs::symlink_metadata(source)?.file_type().is_file()
        || !fs::symlink_metadata(output)?.file_type().is_file()
    {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "source and output must be regular files",
        ));
    }
    let source_canonical = fs::canonicalize(source)?;
    let output_canonical = fs::canonicalize(output)?;
    let source_file = File::open(source)?;
    let output_file = File::open(output)?;
    let source_meta = source_file.metadata()?;
    let output_meta = output_file.metadata()?;
    if !source_meta.is_file()
        || !output_meta.is_file()
        || output_meta.len() == 0
        || source_canonical == output_canonical
        || same_file(&source_file, &output_file)?
    {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid or aliased output file",
        ));
    }
    Ok(())
}

fn same_file(a: &File, b: &File) -> io::Result<bool> {
    use std::os::unix::fs::MetadataExt;
    let a = a.metadata()?;
    let b = b.metadata()?;
    Ok(a.dev() == b.dev() && a.ino() == b.ino())
}
