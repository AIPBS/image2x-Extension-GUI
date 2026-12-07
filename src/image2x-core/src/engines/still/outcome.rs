//! Final disposition of a completed still-image job.

use serde::Deserialize;
use serde_json::Value;

#[derive(Debug, Deserialize)]
pub struct Options {
    delete_original: bool,
    replace_original: bool,
    trash_original: bool,
    trash_replaced: bool,
    output_directory: Option<String>,
    keep_name: bool,
    keep_parent: bool,
    overwrite: bool,
}

pub(crate) fn run(
    id: &str,
    original: &str,
    options: Option<Options>,
    process: impl FnOnce(&crate::ipc::cancel::frames::Cancellation) -> Result<Value, String>,
) -> Result<Value, String> {
    // Publication commits the existing stop boundary before disposition.
    let cancel = crate::ipc::cancel::frames::Cancellation::register(id)?;
    let mut value = process(&cancel)?;
    if value["succeeded"].as_bool() != Some(true) {
        return Ok(value);
    }
    if cancel.try_complete()? {
        return Err("image processing cancelled".into());
    }
    if let Err(error) = finish(id, original, options, &mut value) {
        value["status"] = "Failed".into();
        value["message"] = error.into();
    }
    Ok(value)
}

fn finish(id: &str, original: &str, options: Option<Options>, value: &mut Value) -> Result<(), String> {
    let Some(options) = options else { return Ok(()) };
    let output = value["output_path"].as_str().ok_or("missing image output")?.to_owned();
    let outcome = crate::files::outcome::movement(
        Some(id),
        crate::files::operation::movement::Movement::FinishImage {
            original: original.to_owned(),
            output,
            delete_original: options.delete_original,
            replace_original: options.replace_original,
            trash_original: options.trash_original,
            trash_replaced: options.trash_replaced,
            output_directory: options.output_directory,
            keep_name: options.keep_name,
            keep_parent: options.keep_parent,
            overwrite: options.overwrite,
        },
    ).map_err(|error| error.to_string())?;
    value["output_path"] = outcome["output_path"].clone();
    value["status"] = outcome["status"].clone();
    value["warning"] = outcome["warning"].clone();
    Ok(())
}
