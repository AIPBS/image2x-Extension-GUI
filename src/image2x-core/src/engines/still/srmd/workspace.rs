//! Private SRMD still-image workspace and ownership-aware cleanup.
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT: AtomicU64 = AtomicU64::new(0);

pub(crate) struct Workspace {
    path: PathBuf,
    metadata: fs::Metadata,
}

impl Workspace {
    pub(crate) fn create(original: &str) -> Result<Self, String> {
        let original =
            fs::canonicalize(original).map_err(|error| format!("image source: {error}"))?;
        Self::create_at(original)
    }

    pub(crate) fn create_at_source(original: &str) -> Result<Self, String> {
        let original = std::path::absolute(original).map_err(|error| format!("image source: {error}"))?;
        Self::create_at(original)
    }

    fn create_at(original: PathBuf) -> Result<Self, String> {
        if !original.is_file() {
            return Err("image source is not a file".into());
        }
        let parent = original
            .parent()
            .ok_or("image source directory is missing")?;
        for _ in 0..128 {
            let number = NEXT.fetch_add(1, Ordering::Relaxed);
            let path = parent.join(format!(".image2x-srmd-{}-{number}", std::process::id()));
            let mut builder = fs::DirBuilder::new();
            {
                use std::os::unix::fs::DirBuilderExt;
                builder.mode(0o700);
            }
            match builder.create(&path) {
                Ok(()) => {
                    let metadata = fs::symlink_metadata(&path).map_err(|error| {
                        format!("image staging retained at {}: {error}", path.display())
                    })?;
                    return Ok(Self { path, metadata });
                }
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(format!("image staging: {error}")),
            }
        }
        Err("unable to reserve image staging directory".into())
    }

    pub(crate) fn path(&self) -> &Path {
        &self.path
    }

    pub(crate) fn cleanup(&self) -> Result<(), String> {
        use std::os::unix::fs::MetadataExt;
        let current = fs::symlink_metadata(&self.path).map_err(|error| {
            format!("image staging retained at {}: {error}", self.path.display())
        })?;
        if !current.is_dir()
            || current.dev() != self.metadata.dev()
            || current.ino() != self.metadata.ino()
        {
            return Err(format!(
                "image staging ownership changed; retained at {}",
                self.path.display()
            ));
        }
        fs::remove_dir_all(&self.path)
            .map_err(|error| format!("image staging retained at {}: {error}", self.path.display()))
    }
}
