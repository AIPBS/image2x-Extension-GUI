//! No-clobber still-image publication across filesystems.
use crate::ipc::cancel::frames::Cancellation;
use std::fs::{self, OpenOptions};
use std::io::{Read, Write};
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);

pub(crate) fn publish(input: &Path, output: &Path, cancel: &Cancellation) -> Result<(), String> {
    if input == output {
        return cancel.commit(|| Ok(()));
    }
    let parent = output.parent().ok_or("image output directory is missing")?;
    let (temp, mut file) = (0..128)
        .find_map(|_| {
            let n = NEXT_TEMP.fetch_add(1, Ordering::Relaxed);
            let path = parent.join(format!(".image2x-publish-{}-{n}.tmp", std::process::id()));
            match OpenOptions::new().write(true).create_new(true).open(&path) {
                Ok(file) => Some(Ok((path, file))),
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => None,
                Err(error) => Some(Err(format!("image publication staging: {error}"))),
            }
        })
        .ok_or("unable to allocate image publication staging")??;
    let result = (|| {
        let mut source = fs::File::open(input).map_err(|error| format!("image source: {error}"))?;
        let mut buffer = [0u8; 65536];
        loop {
            if cancel.is_cancelled() {
                return Err("image processing cancelled".into());
            }
            let count = source
                .read(&mut buffer)
                .map_err(|error| format!("image source: {error}"))?;
            if count == 0 {
                break;
            }
            file.write_all(&buffer[..count])
                .map_err(|error| format!("image staging: {error}"))?;
        }
        file.sync_all()
            .map_err(|error| format!("image staging: {error}"))?;
        // The registry lock orders cancellation against the publication point.
        // The source stays intact until the no-clobber destination exists.
        let publish = || {
            crate::image::publication::rename::no_replace(&temp, output)
                .map_err(|error| format!("image publication: {error}"))
        };
        cancel.commit(publish)
    })();
    drop(file);
    let cleanup = match fs::remove_file(&temp) {
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(()),
        result => result,
    };
    match (result, cleanup) {
        (Err(error), Err(cleanup)) => Err(format!(
            "{error}; staging retained at {}: {cleanup}",
            temp.display()
        )),
        (Err(error), Ok(())) => Err(error),
        (Ok(()), Err(error)) => Err(format!(
            "image published; staging retained at {}: {error}",
            temp.display()
        )),
        (Ok(()), Ok(())) => Ok(()),
    }
}
