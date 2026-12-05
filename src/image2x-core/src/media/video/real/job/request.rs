use serde::Deserialize;

use crate::ipc::protocol::{GifEngineSettings, GifFinish};

#[derive(Debug, Deserialize)]
pub struct OutputSettings {
    pub enabled: bool,
    pub video_encoder: Vec<String>,
    pub audio_encoder: Vec<String>,
    pub audio_bitrate_kbps: u32,
    pub pixel_format: Vec<String>,
    pub extra_options: Vec<String>,
}

#[derive(Deserialize)]
pub struct Request {
    pub input_path: String,
    pub engine: String,
    pub settings: GifEngineSettings,
    pub requested_scale: f64,
    pub custom_width: Option<u32>,
    pub custom_height: Option<u32>,
    pub aspect: String,
    pub denoise: i32,
    pub retry_count: u32,
    pub timeout_ms: u64,
    pub bitrate_kbps: i32,
    pub options: Vec<String>,
    #[serde(default)]
    pub output_settings: Option<OutputSettings>,
    pub audio_denoise: Option<f64>,
    pub keep_cache: bool,
    pub finish: GifFinish,
    pub conversion: crate::media::video::prepare::media::Conversion,
    pub segment_enabled: bool,
    pub segment_duration: i32,
    #[serde(default)]
    pub gpu_devices: Option<Vec<crate::media::video::scale::VideoGpu>>,
    #[serde(default)]
    pub gpu_threads: Option<u32>,
    #[serde(default)]
    pub interpolation: Option<crate::engines::frame::workflow::Settings>,
    #[serde(default)]
    pub queue_row: Option<usize>,
}

// Keep existing cache identities stable when equivalent typed options replace argv.
impl std::fmt::Debug for Request {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let mut debug = f.debug_struct("Request");
        debug
            .field("input_path", &self.input_path)
            .field("engine", &self.engine)
            .field("settings", &self.settings)
            .field("requested_scale", &self.requested_scale)
            .field("custom_width", &self.custom_width)
            .field("custom_height", &self.custom_height)
            .field("aspect", &self.aspect)
            .field("denoise", &self.denoise)
            .field("retry_count", &self.retry_count)
            .field("timeout_ms", &self.timeout_ms)
            .field("bitrate_kbps", &self.bitrate_kbps)
            .field("options", &self.output_options(true))
            .field("audio_denoise", &self.audio_denoise)
            .field("keep_cache", &self.keep_cache)
            .field("finish", &self.finish)
            .field("conversion", &self.conversion)
            .field("segment_enabled", &self.segment_enabled)
            .field("segment_duration", &self.segment_duration)
            .field("gpu_devices", &self.gpu_devices)
            .field("gpu_threads", &self.gpu_threads);
        if let Some(settings) = &self.interpolation {
            debug.field(
                "interpolation",
                &format_args!(
                    "{:?}:{:?}:{}:{}:{}:{}:{:?}:{:?}:{}:{}:{}:{}:{}:{}",
                    settings.engine,
                    settings.model,
                    settings.fps_multiple,
                    settings.after_scale,
                    settings.tta,
                    settings.uhd,
                    settings.gpu,
                    settings.gpu_ids,
                    settings.threads,
                    settings.auto_adjust_threads,
                    settings.tile,
                    settings.attempts,
                    settings.multi_gpu,
                    settings.multi_thread
                ),
            );
        }
        debug.finish()
    }
}

impl Request {
    pub(crate) fn output_options(&self, audio_available: bool) -> Vec<String> {
        let Some(settings) = &self.output_settings else {
            return self.options.clone();
        };
        let mut options = Vec::new();
        if settings.enabled {
            if !settings.video_encoder.is_empty() {
                options.push("-c:v".into());
                options.extend(settings.video_encoder.iter().cloned());
            }
            if audio_available && !settings.audio_encoder.is_empty() {
                options.push("-c:a".into());
                options.extend(settings.audio_encoder.iter().cloned());
            }
            if audio_available && settings.audio_bitrate_kbps > 0 {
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
        options.extend(self.options.iter().cloned());
        options
    }
}
