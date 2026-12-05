// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Multi-GPU widget rules shared by the still-image ncnn engines.

use serde::{Deserialize, Serialize};

use crate::engines::selection::Gpu;

#[derive(Debug, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum Request {
    /// The multi-GPU checkbox: at least two detected devices are required.
    MultiGpu {
        checked: bool,
        #[serde(default)]
        devices: Vec<Gpu>,
        /// Waifu2x engine version index; only the current one supports multi-GPU.
        #[serde(default)]
        version_index: Option<i32>,
    },
    /// One device's enable checkbox: two devices always stay enabled.
    Enable {
        devices: Vec<Gpu>,
        index: i32,
        checked: bool,
    },
    /// Converter rows for on-demand assignment: numeric IDs and tile sizes only.
    Converter { devices: Vec<Gpu> },
}

#[derive(Debug, Serialize)]
pub struct Control {
    pub devices: Vec<Gpu>,
    /// The toggle must return to its previous state.
    pub revert: bool,
    pub notice: &'static str,
}

fn control(devices: Vec<Gpu>, revert: bool, notice: &'static str) -> Control {
    Control {
        devices,
        revert,
        notice,
    }
}

fn enabled(devices: &[Gpu]) -> usize {
    devices.iter().filter(|device| device.enabled).count()
}

fn multi_gpu(devices: Vec<Gpu>, checked: bool, version_index: Option<i32>) -> Control {
    if !checked {
        return control(devices, false, "none");
    }
    if devices.is_empty() {
        return control(devices, true, "no_devices");
    }
    if devices.len() < 2 {
        return control(devices, true, "too_few_devices");
    }
    if version_index.is_some_and(|index| index != 0) {
        return control(devices, false, "old_version");
    }
    control(devices, false, "none")
}

fn enable(mut devices: Vec<Gpu>, index: i32, checked: bool) -> Result<Control, String> {
    let index = usize::try_from(index).map_err(|_| "invalid GPU list index")?;
    devices
        .get_mut(index)
        .ok_or("invalid GPU list index")?
        .enabled = checked;
    if enabled(&devices) >= 2 {
        return Ok(control(devices, false, "none"));
    }
    // A multi-GPU engine cannot run with fewer than two devices.
    devices[index].enabled = true;
    Ok(control(devices, false, "minimum_devices"))
}

fn converter(devices: Vec<Gpu>) -> Control {
    let mut rows = Vec::new();
    for device in devices.into_iter().filter(|device| device.enabled) {
        let id = match device.id.trim().parse::<u32>() {
            Ok(id) => id.to_string(),
            Err(_) => return control(Vec::new(), false, "invalid_device"),
        };
        let tile = match device.tile.trim().parse::<u32>() {
            Ok(tile) => tile.to_string(),
            Err(_) => return control(Vec::new(), false, "invalid_device"),
        };
        rows.push(Gpu {
            id,
            tile,
            enabled: true,
        });
    }
    if rows.is_empty() {
        return control(Vec::new(), false, "no_device");
    }
    control(rows, false, "none")
}

pub fn control_request(request: Request) -> Result<Control, String> {
    match request {
        Request::MultiGpu {
            checked,
            devices,
            version_index,
        } => Ok(multi_gpu(devices, checked, version_index)),
        Request::Enable {
            devices,
            index,
            checked,
        } => enable(devices, index, checked),
        Request::Converter { devices } => Ok(converter(devices)),
    }
}

#[cfg(test)]
mod tests {
    use super::{control_request, Request};
    use crate::engines::selection::Gpu;

    fn gpu(id: &str, enabled: bool) -> Gpu {
        Gpu {
            id: id.into(),
            tile: "100".into(),
            enabled,
        }
    }

    fn toggle(count: usize, checked: bool, version: Option<i32>) -> super::Control {
        let devices = (0..count).map(|id| gpu(&id.to_string(), true)).collect();
        control_request(Request::MultiGpu {
            checked,
            devices,
            version_index: version,
        })
        .expect("multi-GPU rule")
    }

    #[test]
    fn multi_gpu_needs_two_detected_devices() {
        let empty = toggle(0, true, None);
        assert_eq!((empty.revert, empty.notice), (true, "no_devices"));
        let single = toggle(1, true, None);
        assert_eq!((single.revert, single.notice), (true, "too_few_devices"));
        let pair = toggle(2, true, None);
        assert_eq!((pair.revert, pair.notice), (false, "none"));
        assert!(!toggle(0, false, None).revert);
    }

    #[test]
    fn old_waifu2x_versions_keep_the_toggle_but_warn() {
        let old = toggle(2, true, Some(1));
        assert_eq!((old.revert, old.notice), (false, "old_version"));
        assert_eq!(toggle(2, true, Some(0)).notice, "none");
    }

    #[test]
    fn disabling_a_device_keeps_two_enabled() {
        let devices = vec![gpu("0", true), gpu("1", true), gpu("2", true)];
        let kept = control_request(Request::Enable {
            devices: devices.clone(),
            index: 1,
            checked: false,
        })
        .expect("device rule");
        assert_eq!(kept.notice, "none");
        assert!(!kept.devices[1].enabled);
        let minimum = control_request(Request::Enable {
            devices: devices[..2].to_vec(),
            index: 0,
            checked: false,
        })
        .expect("device rule");
        assert_eq!(minimum.notice, "minimum_devices");
        assert!(minimum.devices[0].enabled);
        assert!(control_request(Request::Enable {
            devices,
            index: 3,
            checked: true,
        })
        .is_err());
    }

    #[test]
    fn converter_rows_must_be_numeric_and_present() {
        let rows = |devices: Vec<Gpu>| {
            control_request(Request::Converter { devices }).expect("converter rule")
        };
        let valid = rows(vec![
            gpu("0", true),
            Gpu {
                id: "1".into(),
                tile: "64".into(),
                enabled: false,
            },
        ]);
        assert_eq!(valid.notice, "none");
        assert_eq!(valid.devices.len(), 1);
        assert_eq!(valid.devices[0].tile, "100");
        assert_eq!(
            rows(vec![Gpu {
                id: "gpu".into(),
                tile: "100".into(),
                enabled: true,
            }])
            .notice,
            "invalid_device"
        );
        assert_eq!(rows(vec![gpu("0", false)]).notice, "no_device");
    }
}
