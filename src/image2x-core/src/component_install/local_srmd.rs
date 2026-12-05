//! Copy locally supplied SRMD CUDA files without replacing installed files.

use std::fs::{self, File, OpenOptions};
use std::io;
use std::path::Path;

pub(super) fn install(application: &Path, runtime: &Path) -> io::Result<()> {
    let candidates = [
        application.join("src/dependencies/distributable/srmd-cuda"),
        application.join("../dependencies/distributable/srmd-cuda"),
        application.join("dependencies/distributable/srmd-cuda"),
        application.join("../share/image2x/engines/srmd-cuda"),
    ];
    let Some(source) = candidates.iter().find(|path| path.join("windows").is_dir() && path.join("model").is_dir()) else {
        return Ok(());
    };
    let destination = runtime.join("srmd-cuda");
    for directory in ["model", "windows"] {
        let source_directory = source.join(directory);
        let destination_directory = destination.join(directory);
        fs::create_dir_all(&destination_directory)?;
        for entry in fs::read_dir(source_directory)? {
            let entry = entry?;
            if !entry.file_type()?.is_file() {
                continue;
            }
            let mut input = File::open(entry.path())?;
            let destination_file = destination_directory.join(entry.file_name());
            let output = OpenOptions::new().write(true).create_new(true).open(&destination_file);
            let mut output = match output {
                Ok(output) => output,
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(error),
            };
            if let Err(error) = io::copy(&mut input, &mut output) {
                drop(output);
                fs::remove_file(&destination_file)?;
                return Err(error);
            }
            #[cfg(unix)]
            if directory == "windows" && destination_file.extension().is_some_and(|ext| ext == "exe") {
                use std::os::unix::fs::PermissionsExt;
                output.set_permissions(fs::Permissions::from_mode(0o755))?;
            }
        }
    }
    Ok(())
}
