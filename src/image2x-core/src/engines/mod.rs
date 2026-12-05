// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Per-engine still-image jobs and frame engine workflows.

pub(crate) mod anime4k_image;
pub(crate) mod anime4k_still_job;
pub(crate) mod caffe_frames;
pub(crate) mod converter_image;
pub mod frame_job;
pub mod frame_plan;
pub(crate) mod frame_process;
pub(crate) mod frame_progress;
pub(crate) mod frame_transfer;
pub(crate) mod frame_workflow;
pub(crate) mod real_image_job;
pub(crate) mod realcugan_plan;
pub(crate) mod realesrgan_plan;
pub(crate) mod realesrgan_still_job;
pub(crate) mod realsr_plan;
pub(crate) mod srmd_gpu;
pub(crate) mod srmd_job;
pub(crate) mod srmd_plan;
pub(crate) mod srmd_retry;
pub(crate) mod srmd_workspace;
pub(crate) mod waifu2x_gpu;
pub(crate) mod waifu2x_image;
pub(crate) mod waifu2x_job;
pub(crate) mod waifu2x_plan;
pub(crate) mod waifu2x_retry;
