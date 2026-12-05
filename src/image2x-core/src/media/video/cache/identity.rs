//! Selection and attestation of content-identified video caches.
use crate::ipc::cancel::frames::Cancellation;
use crate::media::video::upscale::job::path;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};

pub(crate) fn cache_path(source: &str, settings: &str, reuse: bool) -> Result<PathBuf, String> {
    let source = fs::canonicalize(source).map_err(|e| format!("video source: {e}"))?;
    let mut hash = 0xcbf29ce484222325u64;
    for byte in path(&source)?.bytes().chain(settings.bytes()) {
        hash = (hash ^ u64::from(byte)).wrapping_mul(0x100000001b3);
    }
    let parent = source.parent().ok_or("video source directory is missing")?;
    for number in 0..u64::MAX {
        let candidate = parent.join(format!(".image2x-video-content-{hash:016x}-{number}"));
        match fs::symlink_metadata(&candidate) {
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(candidate),
            Err(error) => return Err(format!("video cache inspection: {error}")),
            Ok(metadata) if reuse && metadata.file_type().is_dir() => {
                let proof = candidate.join(".image2x-source-sha256");
                if fs::symlink_metadata(&proof).is_ok_and(|value| value.file_type().is_file())
                    && fs::read(&proof).is_ok_and(|value| value.as_slice() == settings.as_bytes())
                {
                    return Ok(candidate);
                }
            }
            Ok(_) => {}
        }
    }
    Err("unable to reserve content-identified video cache".into())
}

pub(crate) fn attest(cache: &Path, identity: &str, cancel: &Cancellation) -> Result<(), String> {
    let marker = cache.join(".image2x-source-sha256");
    if fs::symlink_metadata(&marker).is_ok() {
        if fs::symlink_metadata(&marker)
            .map_err(|e| format!("video source identity: {e}"))?
            .file_type()
            .is_file()
            && fs::read(&marker)
                .map_err(|e| format!("video source identity: {e}"))?
                .as_slice()
                == identity.as_bytes()
        {
            return Ok(());
        }
        return Err("video source identity does not match the cache".into());
    }
    for number in 0..128u32 {
        let temporary = cache.join(format!(
            ".image2x-source-proof-{}-{number}.tmp",
            std::process::id()
        ));
        match OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temporary)
        {
            Ok(mut file) => {
                let result = (|| {
                    file.write_all(identity.as_bytes())
                        .and_then(|()| file.sync_all())
                        .map_err(|e| format!("video source identity: {e}"))?;
                    cancel.run_if_active(|| {
                        fs::hard_link(&temporary, &marker)
                            .map_err(|e| format!("publish video source identity: {e}"))?;
                        fs::File::open(cache)
                            .and_then(|directory| directory.sync_all())
                            .map_err(|e| format!("sync video source identity: {e}"))
                    })
                })();
                drop(file);
                let cleanup = fs::remove_file(&temporary);
                return match (result, cleanup) {
                    (Err(error), Err(cleanup)) => Err(format!(
                        "{error}; source identity staging retained at {}: {cleanup}",
                        temporary.display()
                    )),
                    (Err(error), Ok(())) => Err(error),
                    (Ok(()), Err(error)) => Err(format!(
                        "source identity staging retained at {}: {error}",
                        temporary.display()
                    )),
                    (Ok(()), Ok(())) => Ok(()),
                };
            }
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(format!("video source identity: {error}")),
        }
    }
    Err("unable to reserve video source identity staging".into())
}
