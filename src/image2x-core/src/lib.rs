// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

mod compat;
mod engines;
mod files;
mod image;
mod install;
mod ipc;
mod media;
mod platform;
pub mod runtime;
mod state;

pub use engines::frame::{job as frame_job, plan as frame_plan};
pub use install::component as component_install;
pub use ipc::protocol;
pub use runtime::{manifest, paths as runtime_paths, process};
pub use state::{
    finish::{action as finish_action, gate as finish_gate, guard as finish_guard},
    queue::{prepare::Preparation, progress as queue_progress, slots as queue_slots},
    queue_driver, resolution as resolution_state,
    settings::policy as settings_policy,
};

use compat::{engine_probe, plan, policy, suite, utility_probe};
use image::{image_media, resolution};
use install::network;
use media::{animation, apng, gif, video};
use runtime::engine_identity;
use runtime::gpu::{detection as engine_gpu_detection, support as gpu_support};
use state::queue;

use std::path::Path;

use serde_json::Value;
use thiserror::Error;

use ipc::protocol::{ImageJobStage, Request, Response};
use runtime::manifest::{model_records, ModelRecord};
use runtime::process::{run_command, run_engine_test, run_image_job_cancellable, ProcessResult};
use runtime::{runtime_records, RuntimeRecord};

/// Cancel pending finish work when the owning UI's lifetime pipe closes.
pub fn finish_client_disconnected() -> Result<(), String> {
    state::finish::transaction::client_disconnected()
}

/// Cancel a finish transaction whose request connection disappeared.
pub fn finish_request_disconnected(id: &str) -> Result<(), String> {
    state::finish::transaction::cancel(id).map(|_| ())
}

/// Cancel an original finish request after its connection disappears.
pub fn finish_legacy_request_disconnected(id: &str) -> Result<(), String> {
    state::finish::legacy::cancel(id).map(|_| ())
}

#[derive(Debug, Error)]
pub enum CoreError {
    #[error("invalid request: {0}")]
    InvalidRequest(#[from] serde_json::Error),
    #[error("request is missing an id")]
    MissingRequestId,
    #[error("unsupported request type: {0}")]
    UnsupportedRequest(String),
}

pub fn handle_line(line: &str, application_directory: &Path) -> Result<String, CoreError> {
    handle_line_with_disconnect(line, application_directory, None)
}

fn video_response(
    id: String,
    event: &str,
    run: impl FnOnce(
        &str,
        std::sync::Arc<std::sync::atomic::AtomicBool>,
    ) -> Result<serde_json::Value, String>,
) -> Response {
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::Arc;
    let notice = Arc::new(AtomicBool::new(false));
    match run(&id, Arc::clone(&notice)) {
        Ok(mut data) => {
            video::terminal::classify(&mut data);
            Response::ok(id, event, data)
        }
        Err(message) => {
            let mut response = Response::error(id, message);
            if notice.load(Ordering::Acquire) {
                response.data["automatic_uhd"] = serde_json::json!(true);
            }
            response
        }
    }
}

/// Dispatch a request while observing its connection's cancellation state.
pub fn handle_line_with_disconnect(
    line: &str,
    application_directory: &Path,
    disconnected: Option<&std::sync::atomic::AtomicBool>,
) -> Result<String, CoreError> {
    let request: Request = serde_json::from_str(line)?;
    handle_request(request, application_directory, disconnected)
}

pub(crate) fn handle_request(
    request: Request,
    application_directory: &Path,
    disconnected: Option<&std::sync::atomic::AtomicBool>,
) -> Result<String, CoreError> {
    let response = match request {
        Request::DetectEngineGpus { id, engine } => {
            match engine_gpu_detection::run(application_directory, &id, &engine) {
                Ok(data) => Response::ok(id, "engine_gpus", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::InterpolationRuntime { id, engine, model } => {
            match runtime::interpolation_available(application_directory, &engine, &model) {
                Ok(()) => Response::ok(id, "interpolation_runtime", serde_json::json!({})),
                Err(message) => Response::error(id, message),
            }
        }
        Request::RuntimeSnapshot {
            id,
            application_directory,
        } => {
            // The backend owns the snapshot schema, so it validates its own reply.
            let snapshot =
                runtime_paths::snapshot(Path::new(&application_directory)).and_then(|snapshot| {
                    runtime_paths::validate_snapshot(&snapshot)?;
                    serde_json::to_value(snapshot).map_err(std::io::Error::other)
                });
            match snapshot {
                Ok(data) => Response::ok(id, "runtime_snapshot", data),
                Err(error) => Response::error(id, error.to_string()),
            }
        }
        Request::PromotionDecision { id, first_start } => {
            match network::promotion_decision(first_start) {
                Ok(data) => Response::ok(id, "promotion_decision", data),
                Err(error) => Response::error(id, error.to_string()),
            }
        }
        Request::CheckConnectivity { id } => {
            match network::check_connectivity(application_directory) {
                Ok(()) => Response::ok(id, "connectivity_result", serde_json::json!({})),
                Err(error) => Response::error(id, error.to_string()),
            }
        }
        Request::RuntimeLayout {
            id,
            application_directory,
            engine,
            choice,
            model_relative_path,
        } => {
            let selected = match (engine.as_deref(), choice) {
                (Some(engine), None) => Ok(engine),
                (None, Some(choice)) => runtime_paths::engine_for_choice(choice),
                _ => Err(std::io::Error::new(
                    std::io::ErrorKind::InvalidInput,
                    "provide exactly one runtime engine or choice",
                )),
            };
            match selected.and_then(|engine| {
                runtime_paths::layout(
                    Path::new(&application_directory),
                    engine,
                    model_relative_path.as_deref(),
                )
            }) {
                Ok(layout) => Response::ok(id, "runtime_layout", serde_json::to_value(layout)?),
                Err(error) => Response::error(id, error.to_string()),
            }
        }
        Request::EngineIdentity {
            id,
            workload,
            index,
            engine,
        } => match engine_identity::resolve(
            application_directory,
            &workload,
            index,
            engine.as_deref(),
        ) {
            Ok(data) => Response::ok(id, "engine_identity", data),
            Err(message) => Response::error(id, message),
        },
        Request::RuntimePreflight { id, preflight } => Response::ok(
            id,
            "runtime_preflight",
            runtime::preflight::run(application_directory, preflight),
        ),
        Request::RuntimeGuidance {
            id,
            engine,
            snapshot_ready,
        } => Response::ok(
            id,
            "runtime_guidance",
            serde_json::json!({
                "guidance": runtime::preflight::guidance(application_directory, &engine, snapshot_ready)
            }),
        ),
        Request::ImageForceRetry { id, engine_index } => {
            match engines::force_retry::image(engine_index) {
                Ok((family, jobs)) => Response::ok(
                    id,
                    "image_force_retry",
                    serde_json::json!({"family": family, "jobs": jobs}),
                ),
                Err(message) => Response::error(id, message),
            }
        }
        Request::WidgetPolicy { id } => {
            Response::ok(id, "widget_policy", engines::widget_policy::table())
        }
        Request::DownloadFile {
            id,
            url,
            destination,
        } => match network::download(&url, Path::new(&destination), application_directory) {
            Ok(()) => Response::ok(id, "download_file", serde_json::json!({})),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::CheckUpdate {
            id,
            current_version,
        } => match network::check_update(&current_version, application_directory) {
            Ok(result) => Response::ok(id, "update_result", serde_json::to_value(result)?),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::DonationAssets {
            id,
            directory,
            allow_gitee,
        } => {
            let result =
                network::donation_assets(Path::new(&directory), allow_gitee, application_directory);
            Response::ok(id, "donation_assets", serde_json::to_value(result)?)
        }
        Request::CurrentProgress { id, operation } => {
            match state::progress::current::execute(operation) {
                Ok(data) => Response::ok(id, "current_progress", data),
                Err(rejection) => Response::refused(id, "current_progress", rejection.wire_value()),
            }
        }
        Request::UiProgress { id, operation } => match state::progress::ui::execute(operation) {
            Ok(data) => Response::ok(id, "ui_progress", data),
            Err(rejection) => Response::refused(id, "ui_progress", rejection.wire_value()),
        },
        Request::Supporters { id } => match network::supporters(application_directory) {
            Ok(text) => Response::ok(id, "supporters", serde_json::json!({"text": text})),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::ComponentInstallStart {
            id,
            job_id,
            application_directory,
            runtime_directory,
            model_directory,
            mode,
        } => match component_install::start(
            Path::new(&application_directory),
            Path::new(&runtime_directory),
            Path::new(&model_directory),
            &mode,
            &job_id,
        ) {
            Ok(()) => Response::ok(
                id,
                "component_install_started",
                serde_json::json!({
                    "poll_after_ms": 250, "status_timeout_ms": 30000
                }),
            ),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::ComponentInstallPoll { id, job_id } => match component_install::poll(&job_id) {
            Ok(status) => Response::ok(
                id,
                "component_install_status",
                serde_json::to_value(status)?,
            ),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::ComponentInventory {
            id,
            runtime_directory,
            model_directory,
        } => {
            let data = component_install::inventory(
                Path::new(&runtime_directory),
                Path::new(&model_directory),
            );
            Response::ok(id, "component_inventory", serde_json::to_value(data)?)
        }
        Request::Hello { id } => Response::ok(id, "hello", {
            serde_json::json!({
                "protocol": protocol::PROTOCOL_VERSION,
                "capabilities": protocol::CAPABILITIES,
                "budget": protocol::transport_budget(),
            })
        }),
        Request::Capabilities { id } => Response::ok(
            id,
            "capabilities",
            serde_json::json!({"capabilities": protocol::CAPABILITIES}),
        ),
        Request::ImageMedia { id, operation } => match image_media::run(&id, operation) {
            Ok(data) => Response::ok(id, "image_media_result", data),
            Err(message) => Response::error(id, message),
        },
        Request::Ping { id } => Response::ok(id, "pong", serde_json::json!({})),
        Request::VideoWorkflowStart { id, workflow } => {
            match video::interpolation::workflow::start(workflow) {
                Ok(()) => Response::ok(id, "video_workflow_started", serde_json::json!({})),
                Err(message) => Response::error(id, message),
            }
        }
        Request::VideoWorkflowPoll { id, job_id } => {
            match video::interpolation::workflow::poll(&job_id) {
                Ok(data) => Response::ok(id, "video_workflow_action", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::VideoWorkflowRespond {
            id,
            job_id,
            sequence,
            error,
        } => match video::interpolation::workflow::respond(&job_id, sequence, error) {
            Ok(()) => Response::ok(id, "video_workflow_acknowledged", serde_json::json!({})),
            Err(message) => Response::error(id, message),
        },
        Request::VideoWorkflowCancel { id, job_id } => {
            match video::interpolation::workflow::cancel(&job_id) {
                Ok(()) => Response::ok(id, "video_workflow_cancelled", serde_json::json!({})),
                Err(message) => Response::error(id, message),
            }
        }
        Request::DiscoverFiles { id, request } => match ipc::cancel::discovery::register(&id) {
            Ok(reservation) => {
                let result = files::discovery::discover(&request, &reservation.cancellation);
                if reservation.cancellation.is_cancelled() {
                    Response::error(id, "file discovery cancelled".into())
                } else {
                    match result {
                        Ok(result) => Response::ok(id, "discover_files", serde_json::json!(result)),
                        Err(error) => Response::error(id, error.to_string()),
                    }
                }
            }
            Err(error) => Response::error(id, error),
        },
        Request::CancelDiscovery { id, target_id } => {
            match ipc::cancel::discovery::cancel(&target_id) {
                Ok(()) => Response::ok(id, "cancel_discovery", serde_json::json!({})),
                Err(error) => Response::error(id, error),
            }
        }
        Request::FileOperation {
            id,
            operation_id,
            operation,
        } => match files::outcome::file_operation(operation_id.as_deref(), &operation) {
            Ok(data) => Response::ok(id, "file_operation", data),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::ProgressWatch { id, operation } => {
            match state::progress::watch::execute(operation) {
                Ok(data) => Response::ok(id, "progress_watch", data),
                Err(error) => Response::error(id, error),
            }
        }
        Request::FileMovement {
            id,
            operation_id,
            operation,
        } => match files::outcome::movement(operation_id.as_deref(), operation) {
            Ok(data) => Response::ok(id, "file_movement", data),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::FinishAction { id, action } => {
            match finish_action::execute_with_connection(
                &id,
                action,
                application_directory,
                disconnected,
            ) {
                Ok(data) => Response::ok(id, "finish_action", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::Storage { id, operation } => match state::settings::store::execute(&operation) {
            Ok(data) => Response::ok(id, "storage", data),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::SettingsDocument { id, request } => match settings_policy::load(request) {
            Ok(data) => Response::ok(id, "settings_document", data),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::SettingsFinalize {
            id,
            path,
            had_backup,
        } => match settings_policy::finalize(&path, had_backup) {
            Ok(data) => Response::ok(id, "settings_finalize", data),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::SettingsSave {
            id,
            path,
            values,
            migration_complete,
            intent,
        } => match settings_policy::save(path, values, migration_complete, &intent) {
            Ok(data) => Response::ok(id, "settings_save", data),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::SettingsAutoSaveAllowed { id, path } => {
            match settings_policy::auto_save_allowed(&path) {
                Ok(data) => Response::ok(id, "settings_auto_save_allowed", data),
                Err(error) => Response::error(id, error.to_string()),
            }
        }
        Request::SettingsReset { id, path } => match settings_policy::reset(path) {
            Ok(data) => Response::ok(id, "settings_reset", data),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::SettingsGpuOption { id, options, index } => {
            match settings_policy::gpu_option(&options, index) {
                Ok(data) => Response::ok(id, "settings_gpu_option", data),
                Err(error) => Response::error(id, error.to_string()),
            }
        }
        Request::ResolutionState {
            id,
            session,
            operation_id,
            request,
        } => {
            match resolution_state::execute(request, session.as_deref(), operation_id.as_deref()) {
                Ok(data) => Response::ok(id, "resolution_state", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::QueueWaiting {
            id,
            statuses,
            reprocess_finished,
        } => Response::ok(
            id,
            "queue_waiting",
            serde_json::json!({"statuses": queue::waiting_statuses(&statuses, reprocess_finished)}),
        ),
        Request::QueueRemoveCategory {
            id,
            counts,
            kind,
            paths,
            resolutions,
        } => match queue::remove_category(counts, kind, &paths, &resolutions) {
            Ok(data) => Response::ok(id, "queue_remove_category", data),
            Err(error) => Response::error(id, error),
        },
        Request::QueueOpenSelection {
            id,
            selected,
            counts,
        } => match queue::open_selection(selected, counts) {
            Ok(data) => Response::ok(id, "queue_open_selection", data),
            Err(error) => Response::error(id, error),
        },
        Request::QueueSaveCheck { id, counts, path } => {
            match queue::save_check(counts, path.as_deref()) {
                Ok(data) => Response::ok(id, "queue_save_check", data),
                Err(error) => Response::error(id, error),
            }
        }
        Request::QueuePlan {
            id,
            statuses,
            reprocess_finished,
            phase_counts,
        } => {
            let (initial_count, scheduled) = queue::plan(&statuses, reprocess_finished);
            let phases = match queue::phases(&scheduled, &phase_counts) {
                Ok(phases) => phases,
                Err(message) => return Ok(Response::error(id, message).to_json_line()),
            };
            Response::ok(
                id,
                "queue_plan",
                serde_json::json!({
                    "initial_count": initial_count,
                    "scheduled": scheduled,
                    "phases": phases,
                    "progress_max": statuses.len(),
                    "statuses": queue::waiting_statuses(&statuses, reprocess_finished),
                }),
            )
        }
        Request::QueueRestore { id, tables } => match queue::restore(tables) {
            Ok(rows) => Response::ok(id, "queue_restore", serde_json::json!({"rows": rows})),
            Err(error) => Response::error(id, error),
        },
        Request::QueueSlots { id, operation } => match queue_slots::execute(operation) {
            Ok(data) => Response::ok(id, "queue_slots", data),
            Err(message) => Response::error(id, message),
        },
        Request::QueueDriver {
            id,
            queue_id,
            operation,
        } => match queue_driver::execute_scoped(operation, application_directory, queue_id) {
            Ok(data) => Response::ok(id, "queue_driver", data),
            Err(message) => Response::error(id, message),
        },
        Request::QueueStartup {
            id,
            queue_id,
            snapshot,
        } => match state::queue_startup::run(application_directory, &snapshot, &id, queue_id) {
            Ok(data) => Response::ok(id, "queue_startup", data),
            Err(message) => Response::error(id, message),
        },
        Request::QueueProgress { id, operation } => match queue_progress::execute(operation) {
            Ok(data) => Response::ok(id, "queue_progress", data),
            Err(message) => Response::error(id, message),
        },
        Request::QueueFrameRetries {
            id,
            attempts,
            auto_adjust,
            multi_thread,
        } => {
            let retries = queue::frame_retries(attempts, auto_adjust, multi_thread);
            match i32::try_from(retries) {
                Ok(retries) => Response::ok(
                    id,
                    "queue_frame_retries",
                    serde_json::json!({"retry_count": retries}),
                ),
                Err(_) => Response::error(id, "frame retry count exceeds client limit".into()),
            }
        }
        Request::QueueSummary {
            id,
            statuses,
            include_skipped,
            popup,
        } => Response::ok(
            id,
            "queue_summary",
            queue::summary(&statuses, include_skipped, popup),
        ),
        Request::AnimationFlow {
            id,
            operation_id,
            operation,
        } => match files::outcome::animation(operation_id.as_deref(), &id, operation) {
            Ok(data) => Response::ok(id, "animation_flow_result", data),
            Err(message) => Response::error(id, message.to_string()),
        },
        Request::Animation { id, operation } => match animation::run(&id, operation) {
            Ok(data) => Response::ok(id, "animation_result", data),
            Err(message) => Response::error(id, message),
        },
        Request::VideoMedia { id, job } => match video::media::run_request(&id, &job) {
            Ok(data) => Response::ok(id, "video_media_result", data),
            Err(message) => Response::error(id, message),
        },
        Request::VideoUpscale { id, job } => {
            video_response(id, "video_upscale_result", |id, notice| {
                video::upscale::job::run(application_directory, id, &job, notice)
            })
        }
        Request::VideoAssembly { id, job } => match video::output::assembly::run(&id, &job) {
            Ok(data) => Response::ok(id, "video_assembly_result", data),
            Err(message) => Response::error(id, message),
        },
        Request::VideoPrepare { id, job } => match video::prepare::job::run(&id, &job) {
            Ok(data) => Response::ok(id, "video_prepare_result", data),
            Err(message) => Response::error(id, message),
        },
        Request::ProcessVideoReal { id, job } => {
            video_response(id, "video_real_result", |id, notice| {
                video::real::job::run(application_directory, id, &job, notice)
            })
        }
        Request::ProcessVideoInterpolation { id, job } => {
            video_response(id, "video_interpolation_result", |id, notice| {
                video::interpolation::job::run(application_directory, id, &job.into(), notice)
            })
        }
        Request::VideoJobProgress { id, target_id } => {
            match video::job_progress::poll(&target_id) {
                Ok(data) => Response::ok(id, "video_job_progress", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::VideoPolicy { id, policy } => match video::policy::run(&policy) {
            Ok(data) => Response::ok(id, "video_policy_result", data),
            Err(message) => Response::error(id, message),
        },
        Request::VideoProgress { id, progress } => match video::segment::progress::write(&progress)
        {
            Ok(()) => Response::ok(id, "video_progress_result", serde_json::json!({})),
            Err(message) => Response::error(id, message),
        },
        Request::VideoInitialize { id, config } => {
            match video::segment::progress::initialize(&config) {
                Ok(()) => Response::ok(id, "video_initialize_result", serde_json::json!({})),
                Err(message) => Response::error(id, message),
            }
        }
        Request::VideoAdvance { id, segment } => {
            match video::segment::progress::advance(&segment) {
                Ok(start_time) => Response::ok(
                    id,
                    "video_advance_result",
                    serde_json::json!({"start_time": start_time}),
                ),
                Err(message) => Response::error(id, message),
            }
        }
        Request::VideoNext { id, segment } => match video::orchestration::next(&segment) {
            Ok(data) => Response::ok(id, "video_next_result", data),
            Err(message) => Response::error(id, message),
        },
        Request::ProcessGif { id, job } => {
            match gif::job::run_request(application_directory, &id, &job) {
                Ok(mut data) => {
                    animation::flow::classify_result(
                        "gif",
                        &mut data,
                        job.finish.as_ref().or(Some(&job.disposition)),
                    );
                    Response::ok(id, "gif_result", data)
                }
                Err(message) => Response::error(id, message),
            }
        }
        Request::ProcessApng { id, job } => {
            match apng::job::run_request(application_directory, &id, &job) {
                Ok(mut data) => {
                    animation::flow::classify_result("apng", &mut data, job.finish.as_ref());
                    Response::ok(id, "apng_result", data)
                }
                Err(message) => Response::error(id, message),
            }
        }
        Request::ApngProgress { id, target_id } => match apng::progress::poll(&target_id) {
            Ok(data) => Response::ok(id, "apng_progress", data),
            Err(message) => Response::error(id, message),
        },
        Request::ApngScan { id, request } => Response::ok(
            id,
            "apng_scan",
            serde_json::to_value(apng::scan::scan(&request))?,
        ),
        Request::GifProgress { id, target_id } => match gif::progress::poll(&target_id) {
            Ok(data) => Response::ok(id, "gif_progress", data),
            Err(message) => Response::error(id, message),
        },
        Request::VideoResolution { id, height, width } => {
            match resolution::video_resolution(height, width) {
                Ok((height, width, corrected)) => Response::ok(
                    id,
                    "video_resolution",
                    serde_json::json!({ "height": height, "width": width, "corrected": corrected }),
                ),
                Err(message) => Response::error(id, message.to_owned()),
            }
        }
        Request::ResolutionSelection { id, selection } => match resolution::selection(selection) {
            Ok(data) => Response::ok(id, "resolution_selection", data),
            Err(message) => Response::error(id, message.to_owned()),
        },
        Request::ResolutionProbeKind {
            id,
            path,
            image_extensions,
        } => Response::ok(
            id,
            "resolution_probe_kind",
            serde_json::json!({"kind":files::discovery::dimension_probe(&path, &image_extensions)}),
        ),
        Request::ScaleResolution {
            id,
            original_height,
            original_width,
            height,
            width,
            scale,
            video,
        } => {
            let result = match (height, width) {
                (Some(height), Some(width)) => resolution::scale_resolution(
                    original_height,
                    original_width,
                    Some((height, width)),
                    scale,
                    video,
                ),
                (None, None) => resolution::scale_resolution(
                    original_height,
                    original_width,
                    None,
                    scale,
                    video,
                ),
                _ => Err("Both target dimensions are required."),
            };
            match result {
                Ok((height, width, ratio)) => Response::ok(
                    id,
                    "scale_resolution",
                    serde_json::json!({"height": height, "width": width, "ratio": ratio}),
                ),
                Err(message) => Response::error(id, message.to_owned()),
            }
        }
        Request::PlanWaifu2xImage { id, plan } => {
            match engines::still::waifu2x::plan::plan(&plan) {
                Ok(plan) => Response::ok(id, "waifu2x_image_plan", serde_json::to_value(plan)?),
                Err(message) => Response::error(id, message),
            }
        }
        Request::Waifu2xImage {
            id,
            operation,
            outcome,
        } => {
            let original = match &operation {
                engines::still::image::Request::Run { job } => job.original.clone(),
                _ => String::new(),
            };
            match engines::still::outcome::run(&id, &original, outcome, |cancel| {
                engines::still::image::run(&id, operation, application_directory, cancel)
            }) {
                Ok(data) => Response::ok(id, "waifu2x_image_result", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::WaifuGpuPoll { id, job_id } => match engines::still::gpu::poll(&job_id) {
            Ok((count, generation)) => Response::ok(
                id,
                "waifu_gpu_poll",
                serde_json::json!({"count": count, "generation": generation}),
            ),
            Err(message) => Response::error(id, message),
        },
        Request::WaifuForceRetry { id } => match engines::still::retry::force_all() {
            Ok(count) => Response::ok(id, "waifu_force_retry", serde_json::json!({"jobs": count})),
            Err(message) => Response::error(id, message),
        },
        Request::AnimationForceRetry { id, job_id } => {
            match engines::still::retry::force_job(&job_id) {
                Ok(accepted) => Response::ok(
                    id,
                    "animation_force_retry",
                    serde_json::json!({"accepted": accepted}),
                ),
                Err(message) => Response::error(id, message),
            }
        }
        Request::RealesrganForceRetry { id } => {
            match engines::still::retry::force_for("realesrgan-ncnn-vulkan") {
                Ok(count) => Response::ok(
                    id,
                    "realesrgan_force_retry",
                    serde_json::json!({"jobs": count}),
                ),
                Err(message) => Response::error(id, message),
            }
        }
        Request::RealImageForceRetry { id, engine } => {
            if engine != "realsr-ncnn-vulkan" && engine != "realcugan-ncnn-vulkan" {
                Response::error(id, "unsupported Real image engine".into())
            } else {
                match engines::still::retry::force_for(&engine) {
                    Ok(count) => Response::ok(
                        id,
                        "real_image_force_retry",
                        serde_json::json!({"jobs": count}),
                    ),
                    Err(message) => Response::error(id, message),
                }
            }
        }
        Request::WaifuGpuReply {
            id,
            job_id,
            generation,
            devices,
        } => match engines::still::gpu::reply(&job_id, generation, devices) {
            Ok(()) => Response::ok(id, "waifu_gpu_reply", serde_json::json!({})),
            Err(message) => Response::error(id, message),
        },
        Request::ProcessWaifu2xImage {
            id,
            plan,
            options,
            timeout_ms,
            retry_count,
        } => {
            let plan = match engines::still::waifu2x::plan::plan(&plan) {
                Ok(plan) => plan,
                Err(message) => return Ok(Response::error(id, message).to_json_line()),
            };
            let runtime = match runtime_records(application_directory)
                .into_iter()
                .find(|record| record.engine == "waifu2x-ncnn-vulkan" && record.available)
            {
                Some(runtime) => runtime,
                None => {
                    return Ok(
                        Response::error(id, "waifu2x runtime is unavailable".into()).to_json_line()
                    )
                }
            };
            let stages = match engines::still::waifu2x::plan::executable_stages(
                &plan,
                &options,
                &runtime.directory,
            ) {
                Ok(stages) => stages,
                Err(message) => return Ok(Response::error(id, message).to_json_line()),
            };
            if !model_records(application_directory)
                .into_iter()
                .any(|record| record.name == options.model && record.available)
            {
                return Ok(
                    Response::error(id, format!("model is unavailable: {}", options.model))
                        .to_json_line(),
                );
            }
            let program = match runtime.executable.to_str() {
                Some(program) => program,
                None => {
                    return Ok(
                        Response::error(id, "waifu2x executable path is not UTF-8".into())
                            .to_json_line(),
                    )
                }
            };
            let cancellation = match ipc::cancel::frames::Cancellation::register(&id) {
                Ok(cancellation) => cancellation,
                Err(message) => return Ok(Response::error(id, message).to_json_line()),
            };
            let mut result = run_image_job_cancellable(
                program,
                &runtime.directory,
                &stages,
                timeout_ms,
                retry_count,
                &cancellation,
                None,
            );
            if result
                .diagnostic
                .contains("process tree cleanup was not confirmed")
            {
                // The Qt owner must retain staging while descendants may still run.
                result.finished = false;
            }
            match cancellation.try_complete() {
                Ok(true) => {
                    result.output_valid = false;
                    if !result.diagnostic.contains("cancelled") {
                        result.diagnostic = format!("image job cancelled; {}", result.diagnostic);
                    }
                }
                Ok(false) => {}
                Err(message) => return Ok(Response::error(id, message).to_json_line()),
            }
            let mut data = result.wire_value()?;
            data["scale"] = plan.scale.into();
            data["output_path"] = plan
                .stages
                .last()
                .map(|stage| stage.output_path.as_str())
                .into();
            Response::ok(id, "image_result", data)
        }
        Request::PlanRealcuganImage { id, plan } => {
            match engines::still::real::realcugan::plan(&plan) {
                Ok(plan) => Response::ok(id, "realcugan_image_plan", serde_json::to_value(plan)?),
                Err(message) => Response::error(id, message),
            }
        }
        Request::PlanRealesrganImage { id, plan } => {
            match engines::still::realesrgan::plan::plan(&plan) {
                Ok(plan) => Response::ok(id, "realesrgan_image_plan", serde_json::to_value(plan)?),
                Err(message) => Response::error(id, message),
            }
        }
        Request::RealesrganStillJob { id, job } => {
            match engines::still::realesrgan::job::run(&id, application_directory, job) {
                Ok(data) => Response::ok(id, "realesrgan_still_result", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::RealesrganFullJob { id, job, outcome } => {
            let original = job.original.clone();
            match engines::still::outcome::run(&id, &original, outcome, |cancel| {
                engines::still::realesrgan::job::run_full(&id, application_directory, job, cancel)
            }) {
                Ok(data) => Response::ok(id, "realesrgan_still_result", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::RealesrganGpuSelection { id, selection } => {
            match engines::still::realesrgan::plan::select_gpu(selection) {
                Ok(data) => {
                    Response::ok(id, "realesrgan_gpu_selection", serde_json::to_value(data)?)
                }
                Err(message) => Response::error(id, message),
            }
        }
        Request::AnimationGpuSelection { id, selection } => {
            match engines::selection::select(selection) {
                Ok(data) => {
                    Response::ok(id, "animation_gpu_selection", serde_json::to_value(data)?)
                }
                Err(message) => Response::error(id, message),
            }
        }
        Request::VideoOutputOptions { id, settings } => Response::ok(
            id,
            "video_output_options",
            serde_json::json!({"options": video::output::options::plan(&settings)}),
        ),
        Request::VideoUpscalePlan { id, plan } => match video::plan::upscale::plan(&plan) {
            Ok(request) => Response::ok(
                id,
                "video_upscale_plan",
                serde_json::json!({"request": request}),
            ),
            Err(rejection) => Response::ok(
                id,
                "video_upscale_plan",
                serde_json::json!({"rejection": rejection}),
            ),
        },
        Request::VideoRealPlan { id, plan } => match video::plan::real::plan(&plan) {
            Ok(request) => Response::ok(
                id,
                "video_real_plan",
                serde_json::json!({"request": request}),
            ),
            Err(rejection) => Response::ok(
                id,
                "video_real_plan",
                serde_json::json!({"rejection": rejection}),
            ),
        },
        Request::VideoCompletionPlan { id, plan } => Response::ok(
            id,
            "video_completion_plan",
            serde_json::json!({"request": video::plan::completion::request(&plan)}),
        ),
        Request::VideoInterpolationPlan { id, plan } => Response::ok(
            id,
            "video_interpolation_plan",
            serde_json::json!({"settings": video::plan::interpolation::plan(&plan)}),
        ),
        Request::FrameConfig { id, plan } => Response::ok(
            id,
            "frame_config",
            crate::engines::frame::request::config(&plan),
        ),
        Request::FrameRounds { id, plan } => Response::ok(
            id,
            "frame_rounds",
            crate::engines::frame::request::rounds(&plan),
        ),
        Request::MediaRetryCount {
            id,
            requested,
            forced,
        } => Response::ok(
            id,
            "media_retry_count",
            serde_json::json!({"retry_count": media::retry::retry_count(requested, forced)}),
        ),
        Request::RealcuganMediaOptions { id, options } => {
            match engines::still::real::realcugan::media_options(&options) {
                Ok(data) => {
                    Response::ok(id, "realcugan_media_options", serde_json::to_value(data)?)
                }
                Err(message) => Response::error(id, message),
            }
        }
        Request::ApngGeometry { id, request } => match apng::geometry::plan(&request) {
            Ok(data) => Response::ok(id, "apng_geometry", serde_json::to_value(data)?),
            Err(message) => Response::error(id, message),
        },
        Request::Anime4kStill { id, job, outcome } => {
            let original = job.original.clone();
            match engines::still::outcome::run(&id, &original, outcome, |cancel| {
                engines::still::anime4k::job::run(&id, job, application_directory, cancel)
            }) {
                Ok(data) => Response::ok(id, "anime4k_still_result", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::Anime4kDevices { id, text } => Response::ok(
            id,
            "anime4k_devices",
            serde_json::to_value(engines::still::anime4k::devices::parse(&text))?,
        ),
        Request::DeviceControl { id, request } => {
            match engines::still::devices::control_request(request) {
                Ok(data) => Response::ok(id, "device_control", serde_json::to_value(data)?),
                Err(message) => Response::error(id, message),
            }
        }
        Request::VerifyDevices { id, kind, text } => match kind.as_str() {
            "caffe" => Response::ok(
                id,
                "verify_devices",
                engines::still::device_choices::verify_caffe(&text),
            ),
            "interpolation" => Response::ok(
                id,
                "verify_devices",
                engines::frame::request::verify_devices(&text),
            ),
            _ => Response::error(id, "invalid device verification kind".into()),
        },
        Request::DeviceChoices { id, choices } => Response::ok(
            id,
            "device_choices",
            engines::still::device_choices::plan(&choices),
        ),
        Request::StillSlotChoices { id, choices } => {
            match engines::still::slot_choices::plan(&choices) {
                Ok(data) => Response::ok(id, "still_slot_choices", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::GifPlan { id, request } => match gif::plan::plan(&request) {
            Ok(data) => Response::ok(id, "gif_plan", serde_json::to_value(data)?),
            Err(message) => Response::error(id, message),
        },
        Request::AnimationSettings { id, request } => match gif::settings::plan(&request) {
            Ok(data) => Response::ok(id, "animation_settings", data),
            Err(message) => Response::error(id, message),
        },
        Request::CaffeSelection { id, selection } => {
            match engines::still::caffe::still_selection(&selection) {
                Ok(data) => Response::ok(id, "caffe_selection", serde_json::to_value(data)?),
                Err(message) => Response::error(id, message),
            }
        }
        Request::PlanSrmdImage { id, plan } => match engines::still::srmd::plan::plan(&plan) {
            Ok(plan) => Response::ok(id, "srmd_image_plan", serde_json::to_value(plan)?),
            Err(message) => Response::error(id, message),
        },
        Request::SrmdImage { id, job, outcome } => {
            let original = job.original.clone();
            match engines::still::outcome::run(&id, &original, outcome, |cancel| {
                engines::still::srmd::job::run(&id, job, application_directory, cancel)
            }) {
                Ok(data) => Response::ok(id, "srmd_image_result", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::SrmdForceRetry { id } => match engines::still::srmd::retry::force_all() {
            Ok(count) => Response::ok(id, "srmd_force_retry", serde_json::json!({"jobs": count})),
            Err(message) => Response::error(id, message),
        },
        Request::SrmdCompletionPlan { id, completion } => Response::ok(
            id,
            "srmd_completion_plan",
            engines::still::srmd::job::completion(completion),
        ),
        Request::SrmdGpuPoll { id, target_id } => match engines::still::srmd::gpu::poll(&target_id)
        {
            Ok(data) => Response::ok(id, "srmd_gpu_poll", data),
            Err(message) => Response::error(id, message),
        },
        Request::SrmdGpuSupply {
            id,
            target_id,
            stage,
            generation,
            gpu,
            tile,
        } => match engines::still::srmd::gpu::supply(&target_id, stage, generation, gpu, tile) {
            Ok(data) => Response::ok(id, "srmd_gpu_supply", data),
            Err(message) => Response::error(id, message),
        },
        Request::PlanRealsrImage { id, plan } => match engines::still::real::realsr::plan(&plan) {
            Ok(plan) => Response::ok(id, "realsr_image_plan", serde_json::to_value(plan)?),
            Err(message) => Response::error(id, message),
        },
        Request::RealImage { id, job, outcome } => {
            let original = job.original.clone();
            match engines::still::outcome::run(&id, &original, outcome, |cancel| {
                engines::still::real::job::run(&id, job, application_directory, cancel)
            }) {
                Ok(data) => Response::ok(id, "real_image_result", data),
                Err(message) => Response::error(id, message),
            }
        }
        Request::CancelFrames { id, target_id } => match ipc::cancel::frames::check_registry()
            .and_then(|()| state::finish::legacy::cancel(&target_id))
            .and_then(|cancelled| ipc::cancel::frames::check_registry().map(|()| cancelled))
        {
            Ok(cancelled) => Response::ok(
                id,
                "cancel_frames",
                serde_json::json!({"cancelled":cancelled}),
            ),
            Err(error) => Response::error(id, error),
        },
        Request::PlanFrames { id, plan } => match engines::frame::plan::plan(&plan) {
            Ok(data) => Response::ok(id, "frame_plan", data),
            Err(message) => Response::error(id, message),
        },
        Request::ProcessFrames { id, job } => {
            let result = engines::frame::job::run_frame_request(application_directory, &id, &job);
            let mut data = result.process.wire_value()?;
            data["frame_count"] = result.frame_count.into();
            Response::ok(id, "process_frames", data)
        }
        Request::ListModels { id } => {
            let models: Vec<ModelRecord> = model_records(application_directory);
            let proprietary = policy::proprietary(&models, &runtime_records(application_directory));
            Response::ok(
                id,
                "models",
                serde_json::json!({ "models": models, "proprietary": proprietary }),
            )
        }
        Request::ValidateRuntime { id } => {
            let runtimes: Vec<RuntimeRecord> = runtime_records(application_directory);
            let proprietary = policy::proprietary(&model_records(application_directory), &runtimes);
            Response::ok(
                id,
                "runtime",
                serde_json::json!({ "runtimes": runtimes, "proprietary": proprietary }),
            )
        }
        Request::Run {
            id,
            program,
            args,
            cwd,
            output_path,
            timeout_ms,
        } => {
            let working_directory = cwd
                .map(std::path::PathBuf::from)
                .unwrap_or_else(|| application_directory.to_path_buf());
            let result = run_command(
                &program,
                &args,
                &working_directory,
                timeout_ms.unwrap_or(60_000),
                output_path.as_deref().map(Path::new),
            );
            Response::ok(id, "run_result", result.wire_value()?)
        }
        Request::ProcessAnime4kImage { id, job } => {
            match engines::still::anime4k::image::run(application_directory, &id, &job) {
                Ok((result, attempts)) => {
                    let mut data = result.wire_value()?;
                    data["attempts"] = attempts.into();
                    Response::ok(id, "image_result", data)
                }
                Err(message) => Response::error(id, message),
            }
        }
        Request::ProcessImage {
            id,
            engine,
            model,
            input_path,
            output_path,
            args,
            timeout_ms,
            stages,
            retry_count,
            srmd_gpu_on_demand,
        } => {
            if srmd_gpu_on_demand && engine != "srmd-ncnn-vulkan" {
                return Ok(Response::error(
                    id,
                    "on-demand SRMD GPU allocation requires SRMD".into(),
                )
                .to_json_line());
            }
            let cancellation = match ipc::cancel::frames::Cancellation::register(&id) {
                Ok(cancellation) => cancellation,
                Err(message) => {
                    return Ok(Response::error(id, message).to_json_line());
                }
            };
            let runtime = runtime_records(application_directory)
                .into_iter()
                .find(|record| record.engine == engine && record.available);
            let model_available = model_records(application_directory)
                .into_iter()
                .any(|record| record.name == model && record.available);
            let stages = if stages.is_empty() {
                vec![ImageJobStage {
                    input_path: input_path.clone(),
                    output_path: output_path.clone(),
                    args,
                }]
            } else {
                stages
            };
            let gpu_lease = if srmd_gpu_on_demand {
                match engines::still::srmd::gpu::Lease::register(&id) {
                    Ok(lease) => Some(lease),
                    Err(message) => return Ok(Response::error(id, message).to_json_line()),
                }
            } else {
                None
            };
            let mut result = match runtime {
                None => ProcessResult {
                    started: false,
                    finished: false,
                    exit_code: None,
                    timed_out: false,
                    output_valid: false,
                    stdout: String::new(),
                    stderr: String::new(),
                    diagnostic: format!("runtime or model is unavailable: {engine}/{model}"),
                },
                Some(_) if !model_available => ProcessResult {
                    started: false,
                    finished: false,
                    exit_code: None,
                    timed_out: false,
                    output_valid: false,
                    stdout: String::new(),
                    stderr: String::new(),
                    diagnostic: format!("model is unavailable: {model}"),
                },
                Some(_) if !Path::new(&input_path).is_file() => ProcessResult {
                    started: false,
                    finished: false,
                    exit_code: None,
                    timed_out: false,
                    output_valid: false,
                    stdout: String::new(),
                    stderr: String::new(),
                    diagnostic: format!("input image is unavailable: {input_path}"),
                },
                Some(runtime) => run_image_job_cancellable(
                    runtime.executable.to_string_lossy().as_ref(),
                    &runtime.directory,
                    &stages,
                    timeout_ms,
                    retry_count,
                    &cancellation,
                    gpu_lease.as_ref(),
                ),
            };
            match cancellation.try_complete() {
                Ok(true) => {
                    result.output_valid = false;
                    if !result.diagnostic.contains("cancelled") {
                        result.diagnostic = format!("image job cancelled; {}", result.diagnostic);
                    }
                }
                Ok(false) => {}
                Err(message) => return Ok(Response::error(id, message).to_json_line()),
            }
            Response::ok(id, "image_result", result.wire_value()?)
        }
        Request::GpuSupportDiagnosis { id } => match gpu_support::diagnose(application_directory) {
            Ok(output) => Response::ok(
                id,
                "gpu_support_diagnosis",
                serde_json::json!({"output": output}),
            ),
            Err(error) => Response::error(id, error.to_string()),
        },
        Request::CompatibilitySuiteStart {
            id,
            suite_id,
            application_directory,
            test_directory,
        } => match suite::start(application_directory, test_directory, suite_id) {
            Ok(()) => Response::ok(id, "compatibility_suite_started", serde_json::json!({})),
            Err(error) => Response::error(id, error),
        },
        Request::CompatibilitySuiteCancel { id, suite_id } => match suite::cancel(&suite_id) {
            Ok(()) => Response::ok(id, "compatibility_suite_cancelled", serde_json::json!({})),
            Err(error) => Response::error(id, error),
        },
        Request::CompatibilitySuitePoll { id, suite_id } => match suite::poll(&suite_id) {
            Ok(data) => Response::ok(id, "compatibility_suite_progress", data),
            Err(error) => Response::error(id, error),
        },
        Request::CompatibilityPrepare { id, test_directory } => {
            match plan::prepare(Path::new(&test_directory)) {
                Ok(()) => Response::ok(id, "compatibility_prepared", serde_json::json!({})),
                Err(error) => Response::error(id, error.to_string()),
            }
        }
        Request::CompatibilityPlan {
            id,
            application_directory,
            test_directory,
        } => Response::ok(
            id,
            "compatibility_plan",
            serde_json::to_value(plan::plan(
                Path::new(&application_directory),
                Path::new(&test_directory),
            ))?,
        ),
        Request::UtilityProbe {
            id,
            utility,
            directory,
            input_path,
        } => match utility_probe::probe(&utility, Path::new(&directory), Path::new(&input_path)) {
            Ok(passed) => Response::ok(id, "utility_probe", serde_json::json!({"passed": passed})),
            Err(error) => Response::error(id, error),
        },
        Request::CompatibilityProbe {
            id,
            program,
            args,
            cwd,
            output_path,
            timeout_ms,
        } => {
            let result = engine_probe::run_compatibility_probe(
                &program,
                &args,
                Path::new(&cwd),
                timeout_ms,
                Path::new(&output_path),
            );
            Response::ok(id, "compatibility_probe", serde_json::to_value(result)?)
        }
        Request::TestEngine {
            id,
            program,
            args,
            cwd,
            output_path,
            timeout_ms,
            device,
        } => {
            let result = run_engine_test(
                &program,
                &args,
                Path::new(&cwd),
                timeout_ms,
                Path::new(&output_path),
                &device,
            );
            Response::ok(
                id,
                "engine_result",
                serde_json::to_value(result).unwrap_or_else(
                    |_| serde_json::json!({ "error": "failed to serialize engine result" }),
                ),
            )
        }
    };
    Ok(response.to_json_line())
}

pub fn error_line(line: &str, error: &CoreError) -> String {
    let id = serde_json::from_str::<Value>(line)
        .ok()
        .and_then(|value| value.get("id").and_then(Value::as_str).map(str::to_owned))
        .unwrap_or_else(|| "unknown".to_owned());
    Response::error(id, error.to_string()).to_json_line()
}
