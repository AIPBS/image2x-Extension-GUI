//! Encoder, bitrate and pixel-format flags for a finished video.

use serde::Deserialize;

#[derive(Debug, Default, Deserialize)]
pub struct Settings {
    pub enabled: bool,
    #[serde(default)]
    pub video_encoder: Vec<String>,
    #[serde(default)]
    pub audio_encoder: Vec<String>,
    #[serde(default)]
    pub audio_present: bool,
    #[serde(default)]
    pub audio_bitrate_kbps: u32,
    #[serde(default)]
    pub pixel_format: Vec<String>,
    #[serde(default)]
    pub extra_options: Vec<String>,
}

pub(crate) fn plan(settings: &Settings) -> Vec<String> {
    let mut options = Vec::new();
    if settings.enabled {
        if !settings.video_encoder.is_empty() {
            options.push("-c:v".into());
            options.extend(settings.video_encoder.iter().cloned());
        }
        if settings.audio_present && !settings.audio_encoder.is_empty() {
            options.push("-c:a".into());
            options.extend(settings.audio_encoder.iter().cloned());
        }
        if settings.audio_present && settings.audio_bitrate_kbps > 0 {
            options.extend(["-b:a".into(), format!("{}k", settings.audio_bitrate_kbps)]);
        }
    }
    options.push("-pix_fmt".into());
    if settings.enabled && !settings.pixel_format.is_empty() {
        options.extend(settings.pixel_format.iter().cloned());
    } else {
        options.push("yuv420p".into());
    }
    if settings.enabled {
        options.extend(settings.extra_options.iter().cloned());
    }
    options
}

#[cfg(test)]
mod tests {
    use super::{plan, Settings};

    #[test]
    fn keeps_the_default_pixel_format_without_video_settings() {
        assert_eq!(plan(&Settings::default()), ["-pix_fmt", "yuv420p"]);
    }

    #[test]
    fn adds_audio_flags_only_when_audio_is_present() {
        let settings = Settings {
            enabled: true,
            video_encoder: vec!["libx264".into()],
            audio_encoder: vec!["aac".into()],
            audio_bitrate_kbps: 128,
            extra_options: vec!["-crf".into(), "18".into()],
            ..Settings::default()
        };
        let silent = plan(&settings);
        assert_eq!(
            silent,
            ["-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "18"]
        );
        let audible = plan(&Settings {
            audio_present: true,
            ..settings
        });
        assert_eq!(
            audible,
            [
                "-c:v", "libx264", "-c:a", "aac", "-b:a", "128k", "-pix_fmt", "yuv420p", "-crf",
                "18"
            ]
        );
    }
}
