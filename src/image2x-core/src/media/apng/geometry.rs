//! Pass scale and resize geometry for animated PNG output.

use serde::{Deserialize, Serialize};

#[derive(Debug, Deserialize)]
pub struct Request {
    pub source_width: i64,
    pub source_height: i64,
    pub requested_scale: f64,
    #[serde(default)]
    pub custom_width: Option<i64>,
    #[serde(default)]
    pub custom_height: Option<i64>,
}

#[derive(Debug, Serialize)]
pub struct Layout {
    pub scale: u32,
    pub resize_mode: String,
    pub width: u32,
    pub height: u32,
}

fn positive(value: i64, message: &str) -> Result<u32, String> {
    if value <= 0 || value > i64::from(u32::MAX) {
        return Err(message.into());
    }
    Ok(value as u32)
}

pub fn plan(request: &Request) -> Result<Layout, String> {
    if !request.requested_scale.is_finite()
        || request.requested_scale <= 0.0
        || request.requested_scale > f64::from(u32::MAX)
    {
        return Err("invalid APNG scale".into());
    }
    let source_width = positive(request.source_width, "invalid APNG dimensions")?;
    let source_height = positive(request.source_height, "invalid APNG dimensions")?;
    let custom = match (request.custom_width, request.custom_height) {
        (None, None) => None,
        (Some(width), Some(height)) => Some((
            positive(width, "invalid APNG dimensions")?,
            positive(height, "invalid APNG dimensions")?,
        )),
        _ => return Err("invalid APNG output dimensions".into()),
    };
    let resize = custom.is_some() || request.requested_scale.fract() != 0.0;
    let (width, height) = match custom {
        Some(size) => size,
        None if resize => {
            let dimension = |original: u32| -> Result<u32, String> {
                let scaled = (f64::from(original) * request.requested_scale).round();
                if scaled < 1.0 || scaled > f64::from(u32::MAX) {
                    return Err("invalid APNG output dimensions".into());
                }
                Ok(scaled as u32)
            };
            (dimension(source_width)?, dimension(source_height)?)
        }
        None => (0, 0),
    };
    let scale = if resize {
        width
            .div_ceil(source_width)
            .max(height.div_ceil(source_height))
            .max(1)
    } else {
        request.requested_scale as u32
    };
    Ok(Layout {
        scale,
        resize_mode: if resize { "exact" } else { "none" }.to_owned(),
        width,
        height,
    })
}

#[cfg(test)]
mod tests {
    use super::{plan, Request};

    fn request(scale: f64, custom: Option<(i64, i64)>) -> Request {
        Request {
            source_width: 320,
            source_height: 200,
            requested_scale: scale,
            custom_width: custom.map(|size| size.0),
            custom_height: custom.map(|size| size.1),
        }
    }

    #[test]
    fn whole_scales_need_no_resize() {
        let layout = plan(&request(2.0, None)).expect("valid geometry");
        assert_eq!((layout.scale, layout.resize_mode.as_str()), (2, "none"));
        assert_eq!((layout.width, layout.height), (0, 0));
    }

    #[test]
    fn fractional_scales_round_up_the_pass_scale() {
        let layout = plan(&request(1.5, None)).expect("valid geometry");
        assert_eq!(layout.scale, 2);
        assert_eq!(layout.resize_mode, "exact");
        assert_eq!((layout.width, layout.height), (480, 300));
        let custom = plan(&request(3.0, Some((100, 400)))).expect("valid geometry");
        assert_eq!(custom.scale, 2);
        assert_eq!((custom.width, custom.height), (100, 400));
    }

    #[test]
    fn rejects_incomplete_geometry() {
        assert!(plan(&request(0.0, None)).is_err());
        assert!(plan(&request(2.0, Some((0, 10)))).is_err());
        let mut broken = request(2.0, None);
        broken.custom_width = Some(10);
        assert!(plan(&broken).is_err());
        let mut missing = request(2.0, None);
        missing.source_height = 0;
        assert!(plan(&missing).is_err());
    }
}
