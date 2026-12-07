// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

use crate::engines::still::real::realcugan::RealcuganPlanRequest;
use crate::engines::still::real::realsr::RealsrPlanRequest;
use crate::engines::still::realesrgan::plan::RealEsrganPlanRequest;
use crate::engines::still::srmd::plan::SrmdPlanRequest;
use crate::engines::still::waifu2x::plan::Waifu2xPlanRequest;
use crate::image::image_media_request::ImageMediaRequest;
use crate::media::animation::flow::AnimationFlow;
use crate::media::animation::AnimationRequest;
use crate::media::video::interpolation::workflow::WorkflowStart;
use crate::media::video::media::VideoMediaRequest;
use crate::media::video::orchestration::SegmentRequest;
use crate::media::video::policy::VideoPolicy;
use crate::media::video::segment::progress::{Progress, SegmentAdvance, VideoConfig};
use serde::{Deserialize, Serialize};
use serde_json::Value;

pub use crate::engines::frame::workflow::Settings as InterpolationSettings;
pub use crate::engines::still::anime4k::image::{
    GpgpuModel as Anime4kGpgpuModel, Gpu as Anime4kGpu, Settings as Anime4kSettings,
};
pub use crate::engines::still::converter::Settings as ConverterSettings;
pub use crate::media::animation::engine::{CaffeDevice, CaffeSettings};
pub use crate::media::video::prepare::media::Conversion as VideoConversion;
pub use crate::media::video::scale::VideoGpu;
pub use crate::media::video::upscale::job::{
    Gpu as VideoUpscaleGpu, Request as VideoUpscaleRequest,
};

pub const PROTOCOL_VERSION: u32 = 1;

/// Every request this backend accepts. The client asks for the list instead of
/// keeping its own copy.
pub const CAPABILITIES: &[&str] = &[
    "hello",
    "ping",
    "image_media",
    "list_models",
    "validate_runtime",
    "runtime_layout",
    "runtime_snapshot",
    "promotion_decision",
    "run",
    "process_image",
    "process_anime4k_image",
    "anime4k_still",
    "process_waifu2x_image",
    "waifu2x_image",
    "waifu_gpu_poll",
    "waifu_gpu_reply",
    "waifu_force_retry",
    "srmd_gpu_poll",
    "srmd_gpu_supply",
    "srmd_force_retry",
    "process_frames",
    "plan_frames",
    "cancel_frames",
    "video_resolution",
    "resolution_probe_kind",
    "plan_waifu2x_image",
    "plan_realcugan_image",
    "plan_realesrgan_image",
    "realesrgan_still_job",
    "realesrgan_full_job",
    "realesrgan_gpu_selection",
    "animation_gpu_selection",
    "video_output_options",
    "media_retry_count",
    "realcugan_media_options",
    "apng_geometry",
    "realesrgan_force_retry",
    "plan_srmd_image",
    "srmd_image",
    "srmd_completion_plan",
    "plan_realsr_image",
    "real_image",
    "real_image_force_retry",
    "process_gif",
    "gif_progress",
    "process_apng",
    "apng_progress",
    "apng_scan",
    "animation_force_retry",
    "video_media",
    "video_assembly",
    "video_prepare",
    "process_video_real",
    "video_upscale",
    "video_job_progress",
    "animation",
    "animation_flow",
    "discover_files",
    "file_operation",
    "file_movement",
    "finish_action",
    "progress_watch",
    "queue_waiting",
    "queue_plan",
    "queue_restore",
    "queue_summary",
    "queue_progress",
    "ui_progress",
    "storage",
    "queue_slots",
    "queue_driver",
    "queue_startup",
    "queue_frame_retries",
    "download_file",
    "check_update",
    "check_connectivity",
    "component_inventory",
    "donation_assets",
    "supporters",
    "process_video_interpolation",
    "interpolation_runtime",
    "detect_engine_gpus",
    "engine_identity",
    "runtime_preflight",
    "runtime_guidance",
    "image_force_retry",
    "widget_policy",
    "device_control",
    "verify_devices",
    "device_choices",
    "still_slot_choices",
    "anime4k_devices",
    "gif_plan",
    "animation_settings",
    "caffe_selection",
    "video_upscale_plan",
    "video_real_plan",
    "video_completion_plan",
    "video_interpolation_plan",
    "frame_config",
    "frame_rounds",
    "capabilities",
];

/// Fixed waiting policy the client applies to its own blocking requests.
/// Job sizes still come from the caller; this is the overhead around a call,
/// the client-side budgets the queue and engine protocols need, and how long
/// each request type may take when it is sent on its own.
pub fn transport_budget() -> Value {
    serde_json::json!({
        "overhead_ms": 5000,
        "cancel_ms": 3000,
        "cleanup_ms": 5000,
        "gpu_poll_ms": 1000,
        "destructive_attempts": 2,
        "deadlines": {
            // One decision round trip.
            "runtime_layout": 3000,
            "capabilities": 3000,
            "engine_identity": 3000,
            "device_control": 3000,
            "verify_devices": 3000,
            "device_choices": 3000,
            "still_slot_choices": 3000,
            "anime4k_devices": 3000,
            "animation_gpu_selection": 3000,
            "queue_frame_retries": 3000,
            "plan_frames": 3000,
            "frame_config": 3000,
            "frame_rounds": 3000,
            // Planning that reads the settings snapshot and the engines.
            "media_retry_count": 5000,
            "video_output_options": 5000,
            "realcugan_media_options": 5000,
            "gif_plan": 5000,
            "animation_settings": 5000,
            "caffe_selection": 5000,
            "apng_geometry": 5000,
            "apng_scan": 30000,
            "queue_startup": 120000,
            // Planning that walks the runtime and model trees.
            "runtime_snapshot": 30000,
            // A probe waits for the engine to decode one fixture.
            "video_media": 60000,
            "video_policy": 60000,
            // Whole jobs: the caller sizes these, this is the default wait.
            "image_media": 3605000,
            "animation": 3605000,
            "animation_flow": 3605000,
            // Device detection answers once every probe has finished.
            "detect_engine_gpus": i32::MAX,
        },
    })
}

fn default_frame_engine() -> String {
    "ifrnet-ncnn-vulkan".to_owned()
}

/// A frame request without an engine runs the default one, so the client can
/// send the field it holds instead of deciding to omit it.
fn frame_engine<'de, D>(deserializer: D) -> Result<String, D::Error>
where
    D: serde::Deserializer<'de>,
{
    let engine = String::deserialize(deserializer)?;
    Ok(if engine.trim().is_empty() {
        default_frame_engine()
    } else {
        engine
    })
}

fn normal_settings_save() -> String {
    "normal".to_owned()
}

/// One frame-engine folder pass. Core paths override matching argv options.
#[derive(Debug, Deserialize)]
pub struct FrameJob {
    #[serde(default = "default_frame_engine", deserialize_with = "frame_engine")]
    pub engine: String,
    pub model: String,
    pub input_path: String,
    pub output_path: String,
    #[serde(default)]
    pub args: Vec<String>,
    pub timeout_ms: u64,
    pub expected_frames: u32,
    #[serde(default)]
    pub retry_count: u32,
}

/// Settings for one Real-CUGAN GIF request.
#[derive(Debug, Deserialize)]
pub struct GifRequest {
    #[serde(default)]
    pub gpu_on_demand: bool,
    #[serde(
        default,
        deserialize_with = "crate::engines::selection::deserialize_snapshot"
    )]
    pub gpu_devices: Option<Vec<crate::engines::selection::Gpu>>,
    pub input_path: String,
    #[serde(default = "default_gif_engine")]
    pub engine: String,
    #[serde(default)]
    pub output_path: String,
    #[serde(default)]
    pub scale: u32,
    #[serde(default)]
    pub always_use_2x: bool,
    pub denoise: i32,
    #[serde(default)]
    pub model: String,
    #[serde(default)]
    pub options: Vec<String>,
    #[serde(default)]
    pub resize_mode: String,
    #[serde(default)]
    pub width: u32,
    #[serde(default)]
    pub height: u32,
    pub disable_resize: bool,
    pub optimize: bool,
    #[serde(default)]
    pub retry_count: u32,
    pub timeout_ms: u64,
    #[serde(default)]
    pub engine_settings: Option<GifEngineSettings>,
    #[serde(default)]
    pub requested_scale: Option<f64>,
    #[serde(default)]
    pub scale_label: Option<String>,
    #[serde(default)]
    pub naming_denoise: Option<i32>,
    #[serde(default)]
    pub requested_retry: Option<i64>,
    #[serde(default)]
    pub forced_retry: Option<i64>,
    #[serde(default)]
    pub animation_plan: Option<crate::media::gif::plan::Request>,
    #[serde(default)]
    pub realcugan_options: Option<crate::engines::still::real::realcugan::MediaOptions>,
    #[serde(default)]
    pub custom_width: Option<u32>,
    #[serde(default)]
    pub custom_height: Option<u32>,
    #[serde(default)]
    pub aspect: Option<String>,
    #[serde(default)]
    pub finish: Option<GifFinish>,
    #[serde(flatten)]
    pub disposition: GifFinish,
}

/// Engine settings supplied by the animation presentation layer.
#[derive(Deserialize)]
pub struct GifEngineSettings {
    pub model: String,
    pub gpu: Option<String>,
    pub tile: u32,
    pub threads: String,
    pub tta: bool,
    pub gpu_on_demand: bool,
    pub always_use_2x: bool,
    #[serde(default)]
    pub caffe: Option<CaffeSettings>,
    #[serde(default)]
    pub converter: Option<ConverterSettings>,
    #[serde(default)]
    pub anime: Option<Anime4kSettings>,
    #[serde(default)]
    pub devices: Vec<VideoGpu>,
}

impl std::fmt::Debug for GifEngineSettings {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let mut debug = f.debug_struct("GifEngineSettings");
        debug
            .field("model", &self.model)
            .field("gpu", &self.gpu)
            .field("tile", &self.tile)
            .field("threads", &self.threads)
            .field("tta", &self.tta)
            .field("gpu_on_demand", &self.gpu_on_demand)
            .field("always_use_2x", &self.always_use_2x);
        if let Some(settings) = &self.caffe {
            debug.field("caffe", settings);
        }
        if let Some(settings) = &self.converter {
            debug.field("converter", settings);
        }
        if let Some(settings) = &self.anime {
            debug.field("anime", settings);
        }
        if !self.devices.is_empty() {
            debug.field("devices", &self.devices);
        }
        debug.finish()
    }
}

impl GifRequest {
    pub(crate) fn retries(&self) -> Result<u32, String> {
        match (self.requested_retry, self.forced_retry) {
            (None, None) => Ok(self.retry_count),
            (Some(requested), Some(forced)) => {
                u32::try_from(crate::media::retry::retry_count(requested, forced))
                    .map_err(|_| "invalid animation retry count".into())
            }
            _ => Err("invalid animation retry count".into()),
        }
    }

    pub(crate) fn uses_gpu_exchange(&self) -> bool {
        self.engine_settings
            .as_ref()
            .map_or(self.gpu_on_demand, |settings| settings.gpu_on_demand)
    }
}

fn default_gif_engine() -> String {
    "realcugan-ncnn-vulkan".to_owned()
}

/// Optional durable completion policy for a whole GIF job.
#[derive(Debug, Default, Deserialize)]
#[serde(default)]
pub struct GifFinish {
    pub delete_original: bool,
    pub replace_original: bool,
    pub trash_original: bool,
    pub trash_replaced: bool,
    pub output_directory: Option<String>,
    pub keep_name: bool,
    pub keep_parent: bool,
    pub overwrite: bool,
}

#[derive(Debug, Deserialize)]
pub struct ImageJobStage {
    pub input_path: String,
    pub output_path: String,
    #[serde(default)]
    pub args: Vec<String>,
}

/// Public interpolation-only job, without unrelated upscaling controls.
#[derive(Debug, Deserialize)]
pub struct InterpolationVideoRequest {
    source: String,
    interpolation: crate::engines::frame::workflow::Settings,
    timeout_ms: u64,
    bitrate_kbps: i32,
    conversion: crate::media::video::prepare::media::Conversion,
    output_options: Vec<String>,
    #[serde(default)]
    audio_output_options: Vec<String>,
    denoise_level: Option<f64>,
    keep_cache: bool,
    segment_duration: Option<u32>,
    delete_original: bool,
    replace_original: bool,
    trash_original: bool,
    trash_replaced: bool,
    output_directory: Option<String>,
    keep_name: bool,
    keep_parent: bool,
    overwrite: bool,
    #[serde(default)]
    queue_row: Option<usize>,
}

impl From<InterpolationVideoRequest> for crate::media::video::upscale::job::Request {
    fn from(job: InterpolationVideoRequest) -> Self {
        Self {
            source: job.source,
            engine: String::new(),
            model: String::new(),
            caffe: None,
            scale: 1.0,
            custom_width: None,
            custom_height: None,
            denoise: 0,
            tta: false,
            gpu: None,
            tile: 0,
            devices: Vec::new(),
            converter: None,
            anime: None,
            threads: 1,
            retry_count: 0,
            timeout_ms: job.timeout_ms,
            bitrate_kbps: job.bitrate_kbps,
            aspect: "ignore".into(),
            conversion: job.conversion,
            output_options: job.output_options,
            audio_output_options: job.audio_output_options,
            denoise_level: job.denoise_level,
            keep_cache: job.keep_cache,
            delete_original: job.delete_original,
            replace_original: job.replace_original,
            trash_original: job.trash_original,
            trash_replaced: job.trash_replaced,
            output_directory: job.output_directory,
            keep_name: job.keep_name,
            keep_parent: job.keep_parent,
            overwrite: job.overwrite,
            segment_duration: job.segment_duration,
            interpolation: Some(job.interpolation),
            queue_row: job.queue_row,
        }
    }
}

#[derive(Debug, Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum Request {
    DetectEngineGpus {
        id: String,
        engine: String,
    },
    InterpolationRuntime {
        id: String,
        engine: String,
        model: String,
    },
    RuntimeSnapshot {
        id: String,
        application_directory: String,
    },
    PromotionDecision {
        id: String,
        first_start: bool,
    },
    CheckConnectivity {
        id: String,
    },
    RuntimeLayout {
        id: String,
        application_directory: String,
        engine: Option<String>,
        choice: Option<u8>,
        model_relative_path: Option<String>,
    },
    EngineIdentity {
        id: String,
        workload: String,
        #[serde(default)]
        index: Option<usize>,
        #[serde(default)]
        engine: Option<String>,
    },
    RuntimePreflight {
        id: String,
        #[serde(flatten)]
        preflight: crate::runtime::preflight::PreflightRequest,
    },
    RuntimeGuidance {
        id: String,
        engine: String,
        #[serde(default)]
        snapshot_ready: bool,
    },
    ImageForceRetry {
        id: String,
        engine_index: i64,
    },
    WidgetPolicy {
        id: String,
    },
    CurrentProgress {
        id: String,
        #[serde(flatten)]
        operation: crate::state::progress::current::Request,
    },
    UiProgress {
        id: String,
        #[serde(flatten)]
        operation: crate::state::progress::ui::Request,
    },
    AnimationFlow {
        id: String,
        #[serde(default)]
        operation_id: Option<String>,
        #[serde(flatten)]
        operation: AnimationFlow,
    },
    VideoWorkflowStart {
        id: String,
        #[serde(flatten)]
        workflow: WorkflowStart,
    },
    VideoWorkflowPoll {
        id: String,
        job_id: String,
    },
    VideoWorkflowRespond {
        id: String,
        job_id: String,
        sequence: u64,
        error: Option<String>,
    },
    VideoWorkflowCancel {
        id: String,
        job_id: String,
    },
    VideoNext {
        id: String,
        #[serde(flatten)]
        segment: SegmentRequest,
    },
    ImageMedia {
        id: String,
        #[serde(flatten)]
        operation: ImageMediaRequest,
    },
    DownloadFile {
        id: String,
        url: String,
        destination: String,
    },
    CheckUpdate {
        id: String,
        current_version: String,
    },
    DonationAssets {
        id: String,
        directory: String,
        allow_gitee: bool,
    },
    Supporters {
        id: String,
    },
    ComponentInstallStart {
        id: String,
        #[serde(default)]
        job_id: String,
        application_directory: String,
        runtime_directory: String,
        model_directory: String,
        mode: String,
    },
    ComponentInstallPoll {
        id: String,
        #[serde(default)]
        job_id: String,
    },
    ComponentInventory {
        id: String,
        runtime_directory: String,
        model_directory: String,
    },
    VideoAdvance {
        id: String,
        #[serde(flatten)]
        segment: SegmentAdvance,
    },
    VideoInitialize {
        id: String,
        #[serde(flatten)]
        config: VideoConfig,
    },
    VideoProgress {
        id: String,
        #[serde(flatten)]
        progress: Progress,
    },
    VideoPolicy {
        id: String,
        #[serde(flatten)]
        policy: VideoPolicy,
    },
    DiscoverFiles {
        id: String,
        #[serde(flatten)]
        request: crate::files::discovery::DiscoveryRequest,
    },
    CancelDiscovery {
        id: String,
        target_id: String,
    },
    FileOperation {
        id: String,
        #[serde(default)]
        operation_id: Option<String>,
        #[serde(flatten)]
        operation: crate::files::service::FileOperation,
    },
    ProgressWatch {
        id: String,
        #[serde(flatten)]
        operation: crate::state::progress::watch::WatchRequest,
    },
    FileMovement {
        id: String,
        #[serde(default)]
        operation_id: Option<String>,
        #[serde(flatten)]
        operation: crate::files::operation::movement::Movement,
    },
    FinishAction {
        id: String,
        #[serde(flatten)]
        action: crate::state::finish::action::FinishAction,
    },
    Storage {
        id: String,
        #[serde(flatten)]
        operation: crate::state::settings::store::StorageRequest,
    },
    SettingsDocument {
        id: String,
        #[serde(flatten)]
        request: crate::state::settings::policy::SettingsPolicy,
    },
    SettingsFinalize {
        id: String,
        path: String,
        had_backup: bool,
    },
    SettingsSave {
        id: String,
        path: String,
        values: crate::state::settings::document::Values,
        #[serde(default)]
        migration_complete: Option<bool>,
        #[serde(default = "normal_settings_save")]
        intent: String,
    },
    SettingsAutoSaveAllowed {
        id: String,
        path: String,
    },
    SettingsReset {
        id: String,
        path: String,
    },
    SettingsGpuOption {
        id: String,
        options: Vec<crate::state::settings::policy::GpuOption>,
        index: i32,
    },
    ResolutionState {
        id: String,
        #[serde(default)]
        session: Option<String>,
        #[serde(default)]
        operation_id: Option<String>,
        #[serde(flatten)]
        request: crate::state::resolution::Request,
    },
    QueueWaiting {
        id: String,
        statuses: Vec<String>,
        reprocess_finished: bool,
    },
    QueueRemoveCategory {
        id: String,
        counts: [usize; 3],
        kind: usize,
        paths: Vec<String>,
        resolutions: Vec<std::collections::BTreeMap<String, String>>,
    },
    QueueOpenSelection {
        id: String,
        selected: [i32; 3],
        counts: [usize; 3],
    },
    QueueSaveCheck {
        id: String,
        counts: [u32; 3],
        path: Option<String>,
    },
    QueuePlan {
        id: String,
        statuses: Vec<String>,
        reprocess_finished: bool,
        #[serde(default)]
        phase_counts: Vec<usize>,
    },
    QueueRestore {
        id: String,
        tables: Vec<Vec<crate::state::queue::SavedRow>>,
    },
    QueueSlots {
        id: String,
        #[serde(flatten)]
        operation: crate::state::queue::slots::SlotRequest,
    },
    QueueDriver {
        id: String,
        #[serde(default)]
        queue_id: Option<String>,
        #[serde(flatten)]
        operation: crate::state::queue_driver::DriverRequest,
    },
    QueueStartup {
        id: String,
        #[serde(default)]
        queue_id: Option<String>,
        snapshot: Value,
    },
    QueueProgress {
        id: String,
        #[serde(flatten)]
        operation: crate::state::queue::progress::ProgressRequest,
    },
    QueueFrameRetries {
        id: String,
        attempts: u32,
        auto_adjust: bool,
        multi_thread: bool,
    },
    QueueSummary {
        id: String,
        statuses: Vec<String>,
        include_skipped: bool,
        popup: bool,
    },
    Animation {
        id: String,
        #[serde(flatten)]
        operation: AnimationRequest,
    },
    VideoMedia {
        id: String,
        #[serde(flatten)]
        job: VideoMediaRequest,
    },
    VideoUpscale {
        id: String,
        #[serde(flatten)]
        job: crate::media::video::upscale::job::Request,
    },
    VideoAssembly {
        id: String,
        #[serde(flatten)]
        job: crate::media::video::output::assembly::Assembly,
    },
    VideoPrepare {
        id: String,
        #[serde(flatten)]
        job: crate::media::video::prepare::job::Request,
    },
    ProcessVideoReal {
        id: String,
        #[serde(flatten)]
        job: crate::media::video::real::job::Request,
    },
    ProcessVideoInterpolation {
        id: String,
        #[serde(flatten)]
        job: InterpolationVideoRequest,
    },
    VideoJobProgress {
        id: String,
        target_id: String,
    },
    ProcessGif {
        id: String,
        #[serde(flatten)]
        job: GifRequest,
    },
    ProcessApng {
        id: String,
        #[serde(flatten)]
        job: GifRequest,
    },
    ApngProgress {
        id: String,
        target_id: String,
    },
    ApngScan {
        id: String,
        #[serde(flatten)]
        request: crate::media::apng::scan::Request,
    },
    GifProgress {
        id: String,
        target_id: String,
    },
    CancelFrames {
        id: String,
        target_id: String,
    },
    ProcessFrames {
        id: String,
        #[serde(flatten)]
        job: FrameJob,
    },
    PlanFrames {
        id: String,
        #[serde(flatten)]
        plan: crate::engines::frame::plan::FramePlan,
    },
    Hello {
        id: String,
    },
    Capabilities {
        id: String,
    },
    Ping {
        id: String,
    },
    VideoResolution {
        id: String,
        height: i32,
        width: i32,
    },
    ResolutionSelection {
        id: String,
        #[serde(flatten)]
        selection: crate::image::resolution::Selection,
    },
    ResolutionProbeKind {
        id: String,
        path: String,
        image_extensions: String,
    },
    ScaleResolution {
        id: String,
        original_height: i32,
        original_width: i32,
        height: Option<i32>,
        width: Option<i32>,
        scale: Option<f64>,
        video: bool,
    },
    PlanWaifu2xImage {
        id: String,
        #[serde(flatten)]
        plan: Waifu2xPlanRequest,
    },
    Waifu2xImage {
        id: String,
        #[serde(default)]
        outcome: Option<crate::engines::still::outcome::Options>,
        #[serde(flatten)]
        operation: crate::engines::still::image::Request,
    },
    WaifuGpuPoll {
        id: String,
        job_id: String,
    },
    WaifuForceRetry {
        id: String,
    },
    AnimationForceRetry {
        id: String,
        job_id: String,
    },
    RealesrganForceRetry {
        id: String,
    },
    RealImageForceRetry {
        id: String,
        engine: String,
    },
    WaifuGpuReply {
        id: String,
        job_id: String,
        generation: u64,
        devices: Vec<crate::engines::still::waifu2x::plan::Waifu2xDevice>,
    },
    ProcessWaifu2xImage {
        id: String,
        #[serde(flatten)]
        plan: Waifu2xPlanRequest,
        options: crate::engines::still::waifu2x::plan::Waifu2xOptions,
        timeout_ms: u64,
        retry_count: u32,
    },
    PlanRealcuganImage {
        id: String,
        #[serde(flatten)]
        plan: RealcuganPlanRequest,
    },
    PlanRealesrganImage {
        id: String,
        #[serde(flatten)]
        plan: RealEsrganPlanRequest,
    },
    RealesrganStillJob {
        id: String,
        #[serde(flatten)]
        job: crate::engines::still::realesrgan::job::Job,
    },
    RealesrganFullJob {
        id: String,
        #[serde(default)]
        outcome: Option<crate::engines::still::outcome::Options>,
        #[serde(flatten)]
        job: crate::engines::still::realesrgan::job::FullJob,
    },
    RealesrganGpuSelection {
        id: String,
        #[serde(flatten)]
        selection: crate::engines::still::realesrgan::plan::GpuSelection,
    },
    AnimationGpuSelection {
        id: String,
        #[serde(flatten)]
        selection: crate::engines::selection::Request,
    },
    VideoOutputOptions {
        id: String,
        #[serde(flatten)]
        settings: crate::media::video::output::options::Settings,
    },
    VideoUpscalePlan {
        id: String,
        #[serde(flatten)]
        plan: crate::media::video::plan::upscale::UpscalePlan,
    },
    VideoRealPlan {
        id: String,
        #[serde(flatten)]
        plan: crate::media::video::plan::real::RealPlan,
    },
    VideoCompletionPlan {
        id: String,
        #[serde(flatten)]
        plan: crate::media::video::plan::completion::Completion,
    },
    VideoInterpolationPlan {
        id: String,
        #[serde(flatten)]
        plan: crate::media::video::plan::interpolation::InterpolationPlan,
    },
    FrameConfig {
        id: String,
        #[serde(flatten)]
        plan: crate::engines::frame::request::Config,
    },
    FrameRounds {
        id: String,
        #[serde(flatten)]
        plan: crate::engines::frame::request::Rounds,
    },
    MediaRetryCount {
        id: String,
        requested: i64,
        forced: i64,
    },
    RealcuganMediaOptions {
        id: String,
        #[serde(flatten)]
        options: crate::engines::still::real::realcugan::MediaOptions,
    },
    ApngGeometry {
        id: String,
        #[serde(flatten)]
        request: crate::media::apng::geometry::Request,
    },
    Anime4kStill {
        id: String,
        #[serde(default)]
        outcome: Option<crate::engines::still::outcome::Options>,
        #[serde(flatten)]
        job: crate::engines::still::anime4k::job::Job,
    },
    Anime4kDevices {
        id: String,
        text: String,
    },
    DeviceControl {
        id: String,
        #[serde(flatten)]
        request: crate::engines::still::devices::Request,
    },
    VerifyDevices {
        id: String,
        kind: String,
        text: String,
    },
    DeviceChoices {
        id: String,
        #[serde(flatten)]
        choices: crate::engines::still::device_choices::Choices,
    },
    StillSlotChoices {
        id: String,
        #[serde(flatten)]
        choices: crate::engines::still::slot_choices::Choices,
    },
    GifPlan {
        id: String,
        #[serde(flatten)]
        request: crate::media::gif::plan::Request,
    },
    AnimationSettings {
        id: String,
        request: Value,
    },
    CaffeSelection {
        id: String,
        #[serde(flatten)]
        selection: crate::engines::still::caffe::StillSelection,
    },
    PlanSrmdImage {
        id: String,
        #[serde(flatten)]
        plan: SrmdPlanRequest,
    },
    SrmdImage {
        id: String,
        #[serde(default)]
        outcome: Option<crate::engines::still::outcome::Options>,
        #[serde(flatten)]
        job: crate::engines::still::srmd::job::Job,
    },
    SrmdForceRetry {
        id: String,
    },
    SrmdCompletionPlan {
        id: String,
        #[serde(flatten)]
        completion: crate::engines::still::srmd::job::Completion,
    },
    SrmdGpuPoll {
        id: String,
        target_id: String,
    },
    SrmdGpuSupply {
        id: String,
        target_id: String,
        stage: usize,
        generation: u64,
        gpu: String,
        tile: String,
    },
    PlanRealsrImage {
        id: String,
        #[serde(flatten)]
        plan: RealsrPlanRequest,
    },
    RealImage {
        id: String,
        #[serde(default)]
        outcome: Option<crate::engines::still::outcome::Options>,
        #[serde(flatten)]
        job: crate::engines::still::real::job::Job,
    },
    ListModels {
        id: String,
    },
    ValidateRuntime {
        id: String,
    },
    Run {
        id: String,
        program: String,
        #[serde(default)]
        args: Vec<String>,
        cwd: Option<String>,
        output_path: Option<String>,
        timeout_ms: Option<u64>,
    },
    ProcessImage {
        id: String,
        engine: String,
        model: String,
        input_path: String,
        output_path: String,
        #[serde(default)]
        args: Vec<String>,
        timeout_ms: u64,
        #[serde(default)]
        stages: Vec<ImageJobStage>,
        #[serde(default)]
        retry_count: u32,
        #[serde(default)]
        srmd_gpu_on_demand: bool,
    },
    ProcessAnime4kImage {
        id: String,
        #[serde(flatten)]
        job: crate::engines::still::anime4k::image::ImageRequest,
    },
    GpuSupportDiagnosis {
        id: String,
    },
    CompatibilitySuiteStart {
        id: String,
        #[serde(default)]
        suite_id: String,
        application_directory: String,
        test_directory: String,
    },
    CompatibilitySuitePoll {
        id: String,
        #[serde(default)]
        suite_id: String,
    },
    CompatibilitySuiteCancel {
        id: String,
        #[serde(default)]
        suite_id: String,
    },
    CompatibilityPrepare {
        id: String,
        test_directory: String,
    },
    CompatibilityPlan {
        id: String,
        application_directory: String,
        test_directory: String,
    },
    UtilityProbe {
        id: String,
        utility: String,
        directory: String,
        input_path: String,
    },
    CompatibilityProbe {
        id: String,
        program: String,
        #[serde(default)]
        args: Vec<String>,
        cwd: String,
        output_path: String,
        timeout_ms: u64,
    },
    TestEngine {
        id: String,
        program: String,
        #[serde(default)]
        args: Vec<String>,
        cwd: String,
        output_path: String,
        timeout_ms: u64,
        device: String,
    },
}

#[derive(Debug, Serialize)]
pub struct Response {
    pub id: String,
    pub ok: bool,
    pub event: String,
    pub data: Value,
}

impl Response {
    pub fn ok(id: String, event: &str, data: Value) -> Self {
        Self {
            id,
            ok: true,
            event: event.to_owned(),
            data,
        }
    }

    pub fn error(id: String, message: String) -> Self {
        Self {
            id,
            ok: false,
            event: "error".to_owned(),
            // A failed operation reports its message as the diagnostic too, so
            // callers do not have to fall back to the message themselves.
            data: serde_json::json!({ "message": message, "diagnostic": message }),
        }
    }

    /// A rejected request that still names its own event, so the caller can
    /// act on the structured refusal instead of matching message text.
    pub fn refused(id: String, event: &str, data: Value) -> Self {
        Self {
            id,
            ok: false,
            event: event.to_owned(),
            data,
        }
    }

    pub fn to_json_line(&self) -> String {
        let mut line = serde_json::to_string(self).expect("response serialization must succeed");
        line.push('\n');
        line
    }
}

#[cfg(test)]
mod tests {
    use super::{Request, Response, PROTOCOL_VERSION};

    #[test]
    fn parses_ping_request() {
        let request: Request = serde_json::from_str(r#"{"type":"ping","id":"one"}"#)
            .expect("ping request should parse");
        assert!(matches!(request, Request::Ping { id } if id == "one"));
    }

    #[test]
    fn capabilities_cover_every_advertised_request() {
        assert!(super::CAPABILITIES.contains(&"hello"));
        assert!(super::CAPABILITIES.contains(&"process_apng"));
        assert!(super::CAPABILITIES.contains(&"capabilities"));
    }

    #[test]
    fn transport_budget_declares_the_client_waiting_policy() {
        let budget = super::transport_budget();
        assert_eq!(budget["overhead_ms"], serde_json::json!(5000));
        assert_eq!(budget["cancel_ms"], serde_json::json!(3000));
        assert_eq!(budget["cleanup_ms"], serde_json::json!(5000));
        assert_eq!(budget["gpu_poll_ms"], serde_json::json!(1000));
        assert_eq!(budget["destructive_attempts"], serde_json::json!(2));
    }

    #[test]
    fn transport_budget_declares_every_request_deadline() {
        let budget = super::transport_budget();
        for name in [
            "runtime_layout",
            "capabilities",
            "engine_identity",
            "device_control",
            "anime4k_devices",
            "animation_gpu_selection",
            "queue_frame_retries",
            "plan_frames",
            "frame_config",
            "frame_rounds",
            "media_retry_count",
            "video_output_options",
            "realcugan_media_options",
            "gif_plan",
            "caffe_selection",
            "apng_geometry",
            "apng_scan",
            "runtime_snapshot",
            "video_media",
            "video_policy",
            "image_media",
            "animation",
            "animation_flow",
            "detect_engine_gpus",
        ] {
            let declared = &budget["deadlines"][name];
            assert!(declared.as_i64().is_some_and(|ms| ms > 0), "{name}");
        }
        assert_eq!(
            budget["deadlines"]["detect_engine_gpus"],
            serde_json::json!(i32::MAX)
        );
    }

    #[test]
    fn hello_response_contains_protocol_version() {
        let response = Response::ok(
            "one".to_owned(),
            "hello",
            serde_json::json!({ "protocol": PROTOCOL_VERSION }),
        );
        assert!(response.to_json_line().contains("\"protocol\":1"));
    }

    #[test]
    fn parses_engine_identity_request() {
        let request: Request = serde_json::from_str(
            r#"{"type":"engine_identity","id":"identity-one","workload":"video","index":2}"#,
        )
        .expect("engine identity request should parse");
        assert!(matches!(
            request,
            Request::EngineIdentity { workload, index, engine, .. }
                if workload == "video" && index == Some(2) && engine.is_none()
        ));
    }

    #[test]
    fn parses_widget_policy_request() {
        let request: Request =
            serde_json::from_str(r#"{"type":"widget_policy","id":"widget-policy"}"#)
                .expect("widget policy request should parse");
        assert!(matches!(request, Request::WidgetPolicy { id } if id == "widget-policy"));
    }

    #[test]
    fn parses_process_image_request() {
        let request: Request = serde_json::from_str(
            r#"{
                "type":"process_image",
                "id":"image-one",
                "engine":"waifu2x-ncnn-vulkan",
                "model":"waifu2x-upconv-anime",
                "input_path":"/tmp/input.png",
                "output_path":"/tmp/output.png",
                "args":["-i","/tmp/input.png","-o","/tmp/output.png"],
                "timeout_ms":120000
            }"#,
        )
        .expect("image request should parse");
        assert!(matches!(
            request,
            Request::ProcessImage { engine, model, .. }
                if engine == "waifu2x-ncnn-vulkan" && model == "waifu2x-upconv-anime"
        ));
    }

    #[test]
    fn empty_frame_engine_uses_the_default() {
        let request: Request = serde_json::from_str(
            r#"{
                "type":"process_frames",
                "id":"frames-one",
                "engine":"",
                "model":"IFRNet_Vimeo90K",
                "input_path":"/tmp/in",
                "output_path":"/tmp/out",
                "timeout_ms":600000,
                "expected_frames":24
            }"#,
        )
        .expect("frame request should parse");
        assert!(matches!(
            request,
            Request::ProcessFrames { job, .. } if job.engine == "ifrnet-ncnn-vulkan"
        ));
    }

    #[test]
    fn parses_settings_document_requests() {
        let load: Request = serde_json::from_str(
            r#"{
                "type":"settings_document",
                "id":"load-settings",
                "path":"/tmp/settings.ini",
                "legacy_path":"/tmp/legacy.ini",
                "expected_version":"v1.6.1",
                "beta":true
            }"#,
        )
        .expect("settings document request should parse");
        assert!(matches!(
            load,
            Request::SettingsDocument { id, .. } if id == "load-settings"
        ));

        let save: Request = serde_json::from_str(
            r#"{
                "type":"settings_save",
                "id":"save-settings",
                "path":"/tmp/settings.ini",
                "values":{
                    "/settings/TileSize":"128",
                    "/settings/Available_GPUID_srmd":["0"],
                    "/settings/CustFont":[0,1]
                },
                "migration_complete":true,
                "intent":"normal"
            }"#,
        )
        .expect("settings save request should parse");
        let Request::SettingsSave { values, .. } = save else {
            panic!("settings save request should be a save");
        };
        assert_eq!(values.len(), 3);
        assert_eq!(
            values["/settings/CustFont"],
            crate::state::settings::document::Value::Variant(vec![0, 1])
        );
    }
}
