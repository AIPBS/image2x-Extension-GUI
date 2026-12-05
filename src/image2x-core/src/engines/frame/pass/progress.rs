//! Count frame outputs in a single pass or its owned parallel batches.
use std::path::Path;

fn files(directory: &Path, complete_only: bool) -> Result<u64, String> {
    let entries = match std::fs::read_dir(directory) {
        Ok(entries) => entries,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(0),
        Err(error) => return Err(format!("frame progress: {error}")),
    };
    let mut count = 0;
    for entry in entries {
        let entry = entry.map_err(|error| format!("frame progress: {error}"))?;
        let path = entry.path();
        let kind = match entry.file_type() {
            Ok(kind) => kind,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => continue,
            Err(error) => return Err(format!("frame progress: {error}")),
        };
        if kind.is_file()
            && path
                .extension()
                .is_some_and(|ext| ext.eq_ignore_ascii_case("png"))
            && (!complete_only || crate::compat::engine_probe::decode_png(&path).is_ok())
        {
            count += 1;
        }
    }
    Ok(count)
}

pub(crate) fn count(directory: &Path) -> Result<u64, String> {
    let (merged, prefix) = if directory.join("merged").is_dir() {
        ("merged", "batch-")
    } else if directory.join("converter-merged").is_dir() {
        ("converter-merged", "converter-batch-")
    } else {
        return files(directory, false);
    };
    let mut count = files(&directory.join(merged), true)?;
    let entries = match std::fs::read_dir(directory) {
        Ok(entries) => entries,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(0),
        Err(error) => return Err(format!("frame progress: {error}")),
    };
    for entry in entries {
        let entry = entry.map_err(|error| format!("frame progress: {error}"))?;
        let kind = match entry.file_type() {
            Ok(kind) => kind,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => continue,
            Err(error) => return Err(format!("frame progress: {error}")),
        };
        if entry
            .file_name()
            .to_str()
            .is_some_and(|name| name.starts_with(prefix))
            && kind.is_dir()
        {
            count += files(&entry.path().join("engine-pass-0"), true)?;
        }
    }
    Ok(count)
}
