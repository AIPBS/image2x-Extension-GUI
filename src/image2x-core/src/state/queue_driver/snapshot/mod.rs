//! Convert one dispatch-time widget snapshot using the existing job planners.

mod animation;
mod picture;
mod video;

use serde_json::{json, Value};

pub(super) struct Error {
    pub(super) message: String,
    pub(super) code: Option<&'static str>,
}

impl From<String> for Error {
    fn from(message: String) -> Self {
        Self {
            message,
            code: None,
        }
    }
}

impl From<&str> for Error {
    fn from(message: &str) -> Self {
        Self {
            message: message.to_owned(),
            code: None,
        }
    }
}

pub(super) fn animation_preflight(
    choice: super::super::AnimationChoice,
) -> Result<(i32, String, String), String> {
    animation::preflight(choice.index, choice.widgets, choice.device_choices)
}

fn custom(source: &str, owner: Option<&str>) -> Result<Option<[i32; 2]>, String> {
    let result = crate::state::resolution::execute(
        crate::state::resolution::Request::Lookup {
            fullpath: source.to_owned(),
            owner: owner.map(str::to_owned),
        },
        None,
        None,
    )?;
    let record = &result["record"];
    if record.is_null() {
        return Ok(None);
    }
    let dimension = |name: &str| -> Result<i32, String> {
        record[name]
            .as_str()
            .ok_or("custom resolution is missing")?
            .trim()
            .parse::<i32>()
            .map_err(|_| "invalid custom resolution".into())
    };
    Ok(Some([dimension("width")?, dimension("height")?]))
}

pub(super) fn prepare(
    worker: &str,
    row: usize,
    snapshot: &Value,
    owner: Option<&str>,
) -> Result<Value, Error> {
    let id = snapshot["id"].as_str().ok_or("queued job id is missing")?;
    let source = snapshot["source"]
        .as_str()
        .ok_or("queued job source is missing")?;
    snapshot
        .get("choices")
        .filter(|value| value.is_object())
        .ok_or("queued job choices are missing")?;
    let custom = if worker == "video-interpolation" {
        None
    } else {
        custom(source, owner).map_err(|message| Error {
            message,
            code: Some("custom_resolution"),
        })?
    };
    let mut job = match worker {
        "apng-image" | "apng-animation" | "realcugan-ncnn-vulkan-gif" => {
            animation::prepare(worker, snapshot, custom)?
        }
        "video-waifu-srmd-whole"
        | "video-waifu-srmd-segmented"
        | "video-real-ncnn"
        | "video-interpolation" => {
            let custom = custom
                .map(|[width, height]| {
                    Ok::<(u32, u32), String>((
                        u32::try_from(width).map_err(|_| "invalid custom width")?,
                        u32::try_from(height).map_err(|_| "invalid custom height")?,
                    ))
                })
                .transpose()?;
            video::plan_video(snapshot, custom, id, row)?
        }
        _ => picture::prepare(worker, snapshot, custom)?,
    };
    let object = job.as_object_mut().ok_or("invalid planned job")?;
    object.insert("id".into(), json!(id));
    let source_field = match worker {
        "apng-image" | "apng-animation" | "realcugan-ncnn-vulkan-gif" | "video-real-ncnn" => {
            "input_path"
        }
        "video-waifu-srmd-whole" | "video-waifu-srmd-segmented" | "video-interpolation" => "source",
        _ => "original",
    };
    object.insert(source_field.into(), json!(source));
    Ok(job)
}
