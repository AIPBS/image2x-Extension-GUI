//! SRMD still-image pass planning and engine arguments.

use serde::Deserialize;

use crate::engines::still::real::realcugan::{
    self as realcugan_plan, RealcuganPlan, RealcuganPlanRequest,
};

#[derive(Debug, Deserialize)]
pub struct SrmdDevice {
    pub gpu: Option<String>,
    pub tile: i32,
}

#[derive(Debug, Deserialize)]
pub struct SrmdPlanRequest {
    pub input_path: String,
    pub directory: String,
    pub base_name: String,
    pub extension: String,
    pub scale: i32,
    pub denoise: i32,
    pub model_path: String,
    pub tta: bool,
    pub devices: Vec<SrmdDevice>,
}

pub fn plan(request: &SrmdPlanRequest) -> Result<RealcuganPlan, String> {
    if request.model_path.is_empty() || request.devices.is_empty() {
        return Err("invalid SRMD engine settings".into());
    }
    let mut plan = realcugan_plan::plan(&RealcuganPlanRequest {
        input_path: request.input_path.clone(),
        directory: request.directory.clone(),
        base_name: request.base_name.clone(),
        extension: request.extension.clone(),
        scale: request.scale,
        denoise: request.denoise,
        always_use_2x: false,
        settings: None,
    })?;
    if request.devices.len() != 1 && request.devices.len() != plan.stages.len() {
        return Err("SRMD device count does not match the stages".into());
    }
    for (index, stage) in plan.stages.iter_mut().enumerate() {
        if stage.output_path == request.input_path {
            return Err("SRMD output would overwrite the input".into());
        }
        let device = &request.devices[if request.devices.len() == 1 { 0 } else { index }];
        if device.tile < 0 || device.gpu.as_deref() == Some("") {
            return Err("invalid SRMD device settings".into());
        }
        if request.tta {
            stage.args.push("-x".into());
        }
        if let Some(gpu) = &device.gpu {
            stage.args.extend(["-g".into(), gpu.clone()]);
        }
        stage.args.extend([
            "-t".into(),
            device.tile.to_string(),
            "-m".into(),
            request.model_path.clone(),
            "-j".into(),
            "1:1:1".into(),
        ]);
    }
    Ok(plan)
}

#[cfg(test)]
mod tests {
    use super::{plan, SrmdDevice, SrmdPlanRequest};

    fn request(gpu: Option<&str>, tta: bool) -> SrmdPlanRequest {
        SrmdPlanRequest {
            input_path: "/work/input.png".into(),
            directory: "/work".into(),
            base_name: "input".into(),
            extension: "png".into(),
            scale: 2,
            denoise: 1,
            model_path: "/runtime/models-srmd".into(),
            tta,
            devices: vec![SrmdDevice {
                gpu: gpu.map(str::to_owned),
                tile: 100,
            }],
        }
    }

    #[test]
    fn derives_the_srmd_argument_list() {
        let stage = &plan(&request(Some("1"), true))
            .expect("valid SRMD plan")
            .stages[0];
        assert!(stage.args.contains(&"-x".to_owned()));
        assert!(stage.args.windows(2).any(|pair| pair == ["-g", "1"]));
        assert!(stage.args.windows(2).any(|pair| pair == ["-t", "100"]));
        assert!(stage
            .args
            .windows(2)
            .any(|pair| pair == ["-m", "/runtime/models-srmd"]));
        assert!(stage.args.windows(2).any(|pair| pair == ["-j", "1:1:1"]));
    }

    #[test]
    fn omits_the_device_and_tta_options_when_unset() {
        let stage = &plan(&request(None, false)).expect("valid SRMD plan").stages[0];
        assert!(!stage.args.contains(&"-g".to_owned()));
        assert!(!stage.args.contains(&"-x".to_owned()));
    }

    #[test]
    fn rejects_an_empty_gpu_id() {
        assert!(plan(&request(Some(""), false)).is_err());
    }
}
