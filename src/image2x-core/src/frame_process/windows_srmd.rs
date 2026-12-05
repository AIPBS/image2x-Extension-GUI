//! WSL invocation of the locally supplied Windows SRMD programs.

use std::io::ErrorKind;
use std::path::Path;
use std::time::Instant;

use crate::frame_cancel::Cancellation;
use crate::process::ProcessResult;

const GTX: &str = "srmd-cuda-GTX-W2xEX.exe";
const RTX: &str = "srmd-cuda-RTX-W2xEX.exe";

pub(crate) fn is_program(program: &Path) -> bool {
    program.file_name().is_some_and(|name| name == GTX || name == RTX)
        && program.parent().and_then(Path::file_name).is_some_and(|name| name == "windows")
}

pub(super) fn run(
    program: &Path,
    args: &[String],
    cwd: &Path,
    deadline: Instant,
    cancellation: &Cancellation,
    environment: &[(String, String)],
    mut cleanup: Option<(&mut bool, &mut crate::finish_gate::Gate)>,
    fail_on_marker: bool,
    contain_tree: bool,
) -> ProcessResult {
    let mut converted = args.to_vec();
    let mut output = None;
    for option in ["-i", "-o", "-m"] {
        let Some(index) = args.iter().position(|arg| arg == option) else {
            return super::failure(format!("missing SRMD option {option}"));
        };
        let Some(value) = args.get(index + 1) else {
            return super::failure(format!("missing SRMD value for {option}"));
        };
        let path = Path::new(value);
        let path = if path.is_absolute() { path.to_path_buf() } else { cwd.join(path) };
        if option == "-o" {
            match std::fs::symlink_metadata(&path) {
                Err(error) if error.kind() == ErrorKind::NotFound => output = Some(path.clone()),
                Ok(_) => return super::failure("SRMD output already exists"),
                Err(error) => return super::failure(format!("cannot inspect SRMD output: {error}")),
            }
        }
        let Some(path) = path.to_str() else {
            return super::failure("SRMD path is not UTF-8");
        };
        let mut result = super::run_raw(Path::new("wslpath"), &["-w".into(), path.into()], cwd,
            deadline, cancellation, &[], None, false, false);
        if !result.started || !result.finished || result.exit_code != Some(0) || result.timed_out {
            result.diagnostic = format!("WSL path conversion failed: {}", result.diagnostic);
            if let Some((confirmed, _)) = cleanup.as_mut() {
                **confirmed = !result.started || result.finished;
            }
            return result;
        }
        converted[index + 1] = result.stdout.trim_end_matches(['\r', '\n']).to_owned();
        if converted[index + 1].is_empty() {
            result.diagnostic = "WSL path conversion returned an empty path".into();
            if let Some((confirmed, _)) = cleanup.as_mut() {
                **confirmed = true;
            }
            return result;
        }
    }
    let Some(output) = output else {
        return super::failure("missing SRMD output");
    };
    let mut result = super::run_raw(program, &converted, cwd, deadline, cancellation, environment,
        cleanup.as_mut().map(|(confirmed, gate)| (&mut **confirmed, &mut **gate)),
        fail_on_marker, contain_tree);
    let alternate = program.with_file_name(if program.file_name().is_some_and(|name| name == GTX) { RTX } else { GTX });
    let valid_output = crate::engine_probe::decode_png(&output).is_ok();
    if (!result.started || result.finished)
        && (result.exit_code != Some(0) || !result.diagnostic.is_empty() || !valid_output)
        && !result.timed_out && !cancellation.is_cancelled()
        && Instant::now() < deadline && alternate.is_file()
    {
        match std::fs::remove_file(&output) {
            Ok(()) => {}
            Err(error) if error.kind() == ErrorKind::NotFound => {}
            Err(error) => {
                result.diagnostic = format!("cannot remove failed SRMD output: {error}");
                return result;
            }
        }
        let next = super::run_raw(&alternate, &converted, cwd, deadline, cancellation, environment,
            cleanup, fail_on_marker, contain_tree);
        if result.started && !next.started {
            if !result.diagnostic.is_empty() {
                result.diagnostic.push_str("; ");
            }
            result.diagnostic.push_str(&format!("alternate SRMD CUDA variant failed to start: {}", next.diagnostic));
        } else {
            result = next;
        }
        eprintln!("SRMD CUDA Windows variant: {}", alternate.file_name().unwrap_or_default().to_string_lossy());
    } else {
        eprintln!("SRMD CUDA Windows variant: {}", program.file_name().unwrap_or_default().to_string_lossy());
    }
    if result.started && result.finished && result.exit_code == Some(0)
        && result.diagnostic.is_empty() && crate::engine_probe::decode_png(&output).is_err()
    {
        result.diagnostic = "SRMD CUDA did not produce a valid PNG output".into();
    }
    result
}
