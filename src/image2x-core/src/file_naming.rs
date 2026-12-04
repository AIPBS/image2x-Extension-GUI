//! Processing names matching the presentation's legacy path conventions.

use std::io::{self, ErrorKind};
use std::path::Path;

use serde_json::{json, Value};

fn filename(path: &str) -> io::Result<(&str, &str)> {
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
    #[cfg(windows)]
    {
        value = value.replace('\\', "/");
    }
    if value.ends_with('/') {
        value.pop();
    }
    Ok(value)
}

pub(crate) fn image_names(
    input: &str,
    source: &str,
    scale: i32,
    denoise: i32,
    custom: Option<(i32, i32)>,
) -> io::Result<Value> {
    let (base, extension) = filename(input)?;
    let directory = folder(source)?;
    let name = |dimensions: &str| {
        format!("{directory}/{base}_waifu2x_{dimensions}_{denoise}n_{extension}.png")
    };
    let output = name(&format!("{scale}x"));
    let custom_output = custom.map(|(width, height)| name(&format!("{width}x{height}")));
    Ok(
        json!({"base_name": base, "extension": extension, "directory": directory,
              "output": output, "custom_output": custom_output}),
    )
}

pub(crate) fn preprocess_names(path: &str) -> io::Result<Value> {
    let (base, extension) = filename(path)?;
    let directory = folder(path)?;
    Ok(json!({
        "extension": extension,
        "webp": format!("{directory}/{base}_W2xEX_temp.webp"),
        "alpha_png": format!("{directory}/{base}_W2xEX_PPAC.png"),
        "png": format!("{directory}/{base}_W2xEX_{extension}.png")
    }))
}

pub(crate) fn conversion_name(
    original: &str,
    scaled: &str,
    format: &str,
    quality: i32,
    dimensions: &str,
    denoise: Option<i32>,
) -> io::Result<Value> {
    if format.is_empty()
        || !format.bytes().all(|byte| byte.is_ascii_alphanumeric())
        || dimensions.is_empty()
        || dimensions.contains(['/', '\\'])
        || !(0..=100).contains(&quality)
    {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "invalid image conversion settings",
        ));
    }
    let (base, original_extension) = filename(original)?;
    let (_, scaled_extension) = filename(scaled)?;
    if format == scaled_extension && quality == 100 {
        return Ok(json!({"convert": false, "path": scaled}));
    }
    let directory = folder(original)?;
    let noise = denoise
        .map(|value| format!("_{value}n"))
        .unwrap_or_default();
    let compressed = if quality < 100 { "_compressed" } else { "" };
    let original_suffix = if original_extension != format {
        format!("_{original_extension}")
    } else {
        String::new()
    };
    Ok(json!({
        "convert": true,
        "path": format!("{directory}/{base}_waifu2x_{dimensions}{noise}{compressed}{original_suffix}.{format}")
    }))
}
