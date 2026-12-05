//! Processing names matching the presentation's legacy path conventions.

use std::io::{self, ErrorKind};
use std::path::Path;

use serde_json::{json, Value};

pub(crate) fn filename(path: &str) -> io::Result<(&str, &str)> {
    let name = Path::new(path)
        .file_name()
        .and_then(|value| value.to_str())
        .ok_or_else(|| io::Error::new(ErrorKind::InvalidInput, "invalid file name"))?;
    Ok(name.rsplit_once('.').unwrap_or(("", "")))
}

pub(crate) fn folder(path: &str) -> io::Result<String> {
    if path.is_empty() {
        return Err(io::Error::new(ErrorKind::InvalidInput, "empty file path"));
    }
    let parent = Path::new(path).parent().unwrap_or(Path::new("."));
    let parent = if parent.as_os_str().is_empty() {
        Path::new(".")
    } else {
        parent
    };
    let mut value = parent.to_string_lossy().into_owned();
    if value.ends_with('/') {
        value.pop();
    }
    Ok(value)
}

pub(crate) fn image_names(
    input: &str,
    source: &str,
    scale: i32,
    denoise: Option<i32>,
    custom: Option<(i32, i32)>,
) -> io::Result<Value> {
    let (base, extension) = filename(input)?;
    let directory = folder(source)?;
    let name = |dimensions: &str| match denoise {
        Some(denoise) => {
            format!("{directory}/{base}_waifu2x_{dimensions}_{denoise}n_{extension}.png")
        }
        None => format!("{directory}/{base}_waifu2x_{dimensions}_{extension}.png"),
    };
    let output = name(&format!("{scale}x"));
    let custom_output = custom.map(|(width, height)| name(&format!("{width}x{height}")));
    Ok(
        json!({"base_name": base, "extension": extension, "directory": directory,
              "output": output, "custom_output": custom_output}),
    )
}

pub(crate) fn video_names(path: &str) -> io::Result<Value> {
    let (base, extension) = filename(path)?;
    let directory = folder(path)?;
    Ok(json!({
        "base_name": base, "extension": extension, "directory": directory,
        "audio": format!("{directory}/Audio_{base}_{extension}_W2xEX.wav"),
        "split": format!("{directory}/{base}_{extension}_SplitFrames_W2xEX"),
        "scaled": format!("{directory}/{base}_{extension}_SplitFrames_W2xEX/ScaledFrames_W2xEX"),
        "config": format!("{directory}/VideoConfiguration_{base}_{extension}_Waifu2xEX.ini"),
        "vfi_config": format!("{directory}/VideoConfiguration_{base}_{extension}_Waifu2xEX_VFI.ini"),
        "vfi_output": format!("{directory}/{base}_W2xEX_VFI_{extension}.mp4"),
        "rtx_output": format!("{directory}/{base}_rtx_superres_{extension}.mp4"),
        "maxine_output": format!("{directory}/{base}_maxine_{extension}.mp4"),
        "pre": format!("{directory}/{base}_PreVFI_W2xEX"),
        "post": format!("{directory}/{base}_PostVFI_W2xEX"),
        "marker": format!("{directory}/{base}_{extension}_PreVFIDone.W2xEX"),
        "cfr": format!("{directory}/{base}_{extension}_CfrMp4.mp4")
    }))
}

pub(crate) fn video_clip_name(path: &str, token: &str, reservation: &str) -> io::Result<Value> {
    if token.is_empty() || token.len() > 32 || !token.bytes().all(|byte| byte.is_ascii_digit()) {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "invalid clip folder token",
        ));
    }
    if reservation.len() != 36
        || !reservation
            .bytes()
            .all(|byte| byte.is_ascii_hexdigit() || byte == b'-')
    {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "invalid clip reservation identity",
        ));
    }
    let directory = folder(path)?;
    let name = format!("{token}_{reservation}_VideoClipsWaifu2xEX");
    let candidate = format!("{directory}/{name}");
    let marker = Path::new(&candidate).join(".image2x-owner");
    match std::fs::create_dir(&candidate) {
        Ok(()) => {
            use std::io::Write;
            let result = (|| -> io::Result<()> {
                let mut file = std::fs::OpenOptions::new()
                    .write(true)
                    .create_new(true)
                    .open(&marker)?;
                file.write_all(reservation.as_bytes())?;
                file.sync_all()
            })();
            if let Err(error) = result {
                return Err(io::Error::other(format!(
                    "clip reservation could not be confirmed at {candidate}: {error}"
                )));
            }
        }
        Err(error) if error.kind() == ErrorKind::AlreadyExists => {
            if !std::fs::symlink_metadata(&candidate)?.file_type().is_dir()
                || !std::fs::symlink_metadata(&marker)?.file_type().is_file()
                || std::fs::read(&marker)? != reservation.as_bytes()
            {
                return Err(io::Error::other(format!(
                    "clip reservation ownership is unconfirmed at {candidate}"
                )));
            }
        }
        Err(error) => return Err(error),
    }
    Ok(json!({"path": candidate, "name": name}))
}

pub(crate) fn replacement_name(original: &str, output: &str) -> io::Result<Value> {
    let (base, _) = filename(original)?;
    let (_, extension) = filename(output)?;
    if base.is_empty() || extension.is_empty() {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "invalid replacement file name",
        ));
    }
    if std::fs::canonicalize(original)? == std::fs::canonicalize(output)? {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "replacement output aliases the original",
        ));
    }
    Ok(json!({"path": format!("{}/{base}.{extension}", folder(original)?)}))
}

pub(crate) fn video_output_name(
    path: &str,
    dimensions: &str,
    denoise: Option<i32>,
) -> io::Result<Value> {
    if dimensions.is_empty() || dimensions.contains(['/', '\\']) {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "invalid video dimensions",
        ));
    }
    let (base, extension) = filename(path)?;
    let noise = denoise
        .map(|value| format!("{value}n_"))
        .unwrap_or_default();
    Ok(
        json!({"path": format!("{}/{base}_waifu2x_{dimensions}_{noise}{extension}.mp4", folder(path)?)}),
    )
}
