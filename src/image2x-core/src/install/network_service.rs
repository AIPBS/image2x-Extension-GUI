//! Network policy for application metadata and small UI assets.

use std::fs::{self, OpenOptions};
use std::io;
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};

use serde::Serialize;
use serde_json::Value;

use crate::runtime::process::run_command;
use crate::state::qt_ini::{self, IniValue};

const USER_AGENT: &str = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/88.0.4324.96 Safari/537.36";
const RELEASE_URL: &str =
    "https://api.github.com/repos/AIPBS/image2x-Extension-GUI/releases/latest";
const GITHUB_ASSETS: &str =
    "https://raw.githubusercontent.com/AaronFeng753/Waifu2x-Extension-GUI/master/.github";
const GITEE_ASSETS: &str =
    "https://gitee.com/aaronfeng0711/Waifu2x-Extension-GUI/raw/master/.github";

pub fn promotion_decision(first_start: bool) -> io::Result<Value> {
    if first_start {
        return Ok(serde_json::json!({"notify": false, "popup": false}));
    }
    let mut random = [0u8; 1];
    #[cfg(unix)]
    {
        use std::io::Read;
        fs::File::open("/dev/urandom")?.read_exact(&mut random)?;
    }
    #[cfg(windows)]
    {
        #[link(name = "bcrypt")]
        unsafe extern "system" {
            fn BCryptGenRandom(
                algorithm: *mut std::ffi::c_void,
                buffer: *mut u8,
                length: u32,
                flags: u32,
            ) -> i32;
        }
        // SAFETY: the system RNG writes exactly one byte into a live buffer.
        let status = unsafe { BCryptGenRandom(std::ptr::null_mut(), random.as_mut_ptr(), 1, 2) };
        if status < 0 {
            return Err(io::Error::other(format!(
                "system random generator failed: {status:#x}"
            )));
        }
    }
    Ok(serde_json::json!({"notify": true, "popup": random[0] < 64}))
}

fn downloader(url: &str, application: &Path) -> io::Result<(String, Vec<String>)> {
    if !url.starts_with("https://") || url.chars().any(char::is_control) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid HTTPS URL",
        ));
    }
    #[cfg(windows)]
    {
        let executable = application.join("wget_waifu2xEX.exe");
        let program = executable.to_str().ok_or_else(|| {
            io::Error::new(io::ErrorKind::InvalidInput, "downloader path is not UTF-8")
        })?;
        Ok((
            program.to_owned(),
            vec![
                format!("--user-agent={USER_AGENT}"),
                "--timeout=15".into(),
                "--tries=1".into(),
                "--https-only".into(),
                "--max-redirect=10".into(),
            ],
        ))
    }
    #[cfg(not(windows))]
    {
        let _ = application;
        Ok((
            "curl".to_owned(),
            [
                "--fail",
                "--silent",
                "--show-error",
                "--location",
                "--proto",
                "=https",
                "--proto-redir",
                "=https",
                "--connect-timeout",
                "15",
                "--max-time",
                "30",
                "--max-filesize",
                "67108864",
                "--user-agent",
                USER_AGENT,
            ]
            .into_iter()
            .map(str::to_owned)
            .collect(),
        ))
    }
}

pub fn download(url: &str, destination: &Path, application: &Path) -> io::Result<()> {
    download_with_minimum(url, destination, application, 1)
}

fn download_with_minimum(
    url: &str,
    destination: &Path,
    application: &Path,
    minimum_size: u64,
) -> io::Result<()> {
    if destination.as_os_str().is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "empty destination",
        ));
    }
    let (program, mut args) = downloader(url, application)?;
    let parent = destination
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    static NEXT: AtomicU64 = AtomicU64::new(0);
    let temporary = loop {
        let candidate = parent.join(format!(
            ".image2x-download-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        match OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&candidate)
        {
            Ok(file) => {
                drop(file);
                break candidate;
            }
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        }
    };
    // The request owns its private temporary file until the child is reaped.
    let result = (|| {
        let output = temporary
            .to_str()
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "non-UTF-8 path"))?;
        args.extend([
            if cfg!(windows) { "-O" } else { "--output" }.to_owned(),
            output.to_owned(),
            "--".to_owned(),
            url.to_owned(),
        ]);
        let result = run_command(&program, &args, application, 35_000, Some(&temporary));
        if !result.started
            || !result.finished
            || result.timed_out
            || result.exit_code != Some(0)
            || !result.output_valid
        {
            return Err(io::Error::other(format!(
                "download failed: {} {}",
                result.diagnostic,
                result.stderr.trim()
            )));
        }
        let size = fs::metadata(&temporary)?.len();
        if size < minimum_size {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "download is too small",
            ));
        }
        if size > 67_108_864 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "download exceeds size limit",
            ));
        }
        fs::rename(&temporary, destination)
    })();
    if result.is_err() {
        let _ = fs::remove_file(&temporary);
    }
    result
}

#[derive(Serialize)]
pub struct DonationResult {
    pub list_downloaded: bool,
    pub github_qr: bool,
    pub gitee_attempted: bool,
    pub gitee_qr: bool,
    pub diagnostics: Vec<String>,
    pub qr_path: Option<std::path::PathBuf>,
}

pub fn donation_assets(directory: &Path, allow_gitee: bool, application: &Path) -> DonationResult {
    let list_path = directory.join("TopSupportersList_W2xEX.ini");
    let list_url = |base: &str| format!("{base}/TopSupportersList_W2xEX.ini");
    let mut diagnostics = Vec::new();
    let list_downloaded = match download(&list_url(GITHUB_ASSETS), &list_path, application) {
        Ok(()) => true,
        Err(error) => {
            diagnostics.push(format!("GitHub supporter list: {error}"));
            if allow_gitee {
                match download(&list_url(GITEE_ASSETS), &list_path, application) {
                    Ok(()) => true,
                    Err(error) => {
                        diagnostics.push(format!("Gitee supporter list: {error}"));
                        false
                    }
                }
            } else {
                false
            }
        }
    };
    let mut valid_qr = |base: &str, name: &str| {
        let path = directory.join(name);
        match download_with_minimum(
            &format!("{base}/Online_Donate_QRCode.jpg"),
            &path,
            application,
            100_001,
        ) {
            Ok(()) => true,
            Err(error) => {
                diagnostics.push(format!("{name}: {error}"));
                false
            }
        }
    };
    let github_qr = valid_qr(GITHUB_ASSETS, "Online_Donate_QRCode_Github.jpg");
    let gitee_attempted = !github_qr && allow_gitee;
    let gitee_qr = gitee_attempted && valid_qr(GITEE_ASSETS, "Online_Donate_QRCode_Gitee.jpg");
    let qr_path = if github_qr {
        Some(directory.join("Online_Donate_QRCode_Github.jpg"))
    } else if gitee_qr {
        Some(directory.join("Online_Donate_QRCode_Gitee.jpg"))
    } else {
        None
    };
    DonationResult {
        list_downloaded,
        github_qr,
        gitee_attempted,
        gitee_qr,
        diagnostics,
        qr_path,
    }
}

/// Read the cached supporters text, preserving the fallback when it is absent.
pub fn supporters(directory: &Path) -> io::Result<Option<String>> {
    let bytes = match fs::read(directory.join("TopSupportersList_W2xEX.ini")) {
        Ok(bytes) => bytes,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error),
    };
    let values = qt_ini::parse(&bytes, true)?;
    match values.get("TopSupportersList/List") {
        Some(IniValue::String(value)) if !value.trim().is_empty() => Ok(Some(value.clone())),
        _ => Ok(None),
    }
}

#[derive(Serialize)]
pub struct UpdateResult {
    pub latest_version: String,
    pub change_log: String,
    pub update_available: bool,
}

fn fetch_text(url: &str, application: &Path) -> io::Result<String> {
    let (program, mut args) = downloader(url, application)?;
    if cfg!(windows) {
        args.extend(["-O".into(), "-".into()]);
    }
    args.extend(["--".to_owned(), url.to_owned()]);
    let result = run_command(&program, &args, application, 35_000, None);
    if !result.started
        || !result.finished
        || result.timed_out
        || result.exit_code != Some(0)
        || result.diagnostic.contains("truncated")
    {
        return Err(io::Error::other(format!(
            "network request failed: {} {}",
            result.diagnostic,
            result.stderr.trim()
        )));
    }
    if result.stdout.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::UnexpectedEof,
            "network response is empty",
        ));
    }
    Ok(result.stdout)
}

pub fn check_connectivity(application: &Path) -> io::Result<()> {
    let url = "https://raw.githubusercontent.com/AaronFeng753/Waifu2x-Extension-GUI/master/.github/ConnectivityTest_githubusercontent.txt";
    fetch_text(url, application).map(|_| ())
}

pub fn check_update(current_version: &str, application: &Path) -> io::Result<UpdateResult> {
    let output = fetch_text(RELEASE_URL, application)?;
    let release: Value = serde_json::from_str(&output).map_err(io::Error::other)?;
    let latest = release
        .get("tag_name")
        .and_then(Value::as_str)
        .unwrap_or("")
        .trim();
    if latest.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "release version is missing",
        ));
    }
    let current = version(current_version);
    let new = version(latest);
    let count = current.len().max(new.len());
    let update_available = (0..count)
        .map(|i| new.get(i).copied().unwrap_or(0))
        .cmp((0..count).map(|i| current.get(i).copied().unwrap_or(0)))
        .is_gt();
    Ok(UpdateResult {
        latest_version: latest.to_owned(),
        change_log: release
            .get("body")
            .and_then(Value::as_str)
            .unwrap_or("")
            .trim()
            .to_owned(),
        update_available,
    })
}

fn version(value: &str) -> Vec<u64> {
    let value = value.strip_prefix('v').unwrap_or(value);
    let mut result = Vec::new();
    for part in value.split('.') {
        let digits: String = part.chars().take_while(char::is_ascii_digit).collect();
        let Ok(number) = digits.parse::<u64>() else {
            break;
        };
        result.push(number);
        if digits.len() != part.len() {
            break;
        }
    }
    result
}
