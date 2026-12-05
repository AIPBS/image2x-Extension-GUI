// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Per-engine still-image jobs and frame engine workflows.

mod frame;
mod still;

// The rest of the crate still names these modules by their former flat paths.
pub use frame::job as frame_job;
pub(crate) use frame::pass::process as frame_process;
pub(crate) use frame::pass::progress as frame_progress;
pub(crate) use frame::pass::transfer as frame_transfer;
pub use frame::plan as frame_plan;
pub(crate) use frame::workflow as frame_workflow;
pub(crate) use still::anime4k::image as anime4k_image;
pub(crate) use still::anime4k::job as anime4k_still_job;
pub(crate) use still::caffe as caffe_frames;
pub(crate) use still::converter as converter_image;
pub(crate) use still::gpu as waifu2x_gpu;
pub(crate) use still::image as waifu2x_image;
pub(crate) use still::real::job as real_image_job;
pub(crate) use still::real::realcugan as realcugan_plan;
pub(crate) use still::real::realsr as realsr_plan;
pub(crate) use still::realesrgan::job as realesrgan_still_job;
pub(crate) use still::realesrgan::plan as realesrgan_plan;
pub(crate) use still::retry as waifu2x_retry;
pub(crate) use still::srmd::gpu as srmd_gpu;
pub(crate) use still::srmd::job as srmd_job;
pub(crate) use still::srmd::plan as srmd_plan;
pub(crate) use still::srmd::retry as srmd_retry;
pub(crate) use still::waifu2x::plan as waifu2x_plan;
