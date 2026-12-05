// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Video, GIF, APNG and animation workflows with segmenting and caches.

pub(crate) mod animation;
pub(crate) mod animation_engine;
pub(crate) mod animation_flow;
pub(crate) mod animation_parallel;
pub(crate) mod apng_codec;
pub(crate) mod apng_job;
pub(crate) mod apng_metadata;
pub(crate) mod apng_progress;
pub(crate) mod gif_engine;
pub(crate) mod gif_job;
pub(crate) mod gif_media;
pub(crate) mod gif_policy;
pub(crate) mod gif_progress;
pub(crate) mod video_alternate_cache;
pub(crate) mod video_assembly;
pub(crate) mod video_audio;
pub(crate) mod video_cache_cleanup;
pub(crate) mod video_cache_identity;
pub(crate) mod video_clips;
pub(crate) mod video_interpolation_job;
pub(crate) mod video_job_progress;
pub(crate) mod video_media;
pub(crate) mod video_orchestration;
pub(crate) mod video_policy;
pub(crate) mod video_prepare;
pub(crate) mod video_prepare_legacy;
pub(crate) mod video_prepare_media;
pub(crate) mod video_prepare_recovery;
pub(crate) mod video_progress;
pub(crate) mod video_real_cleanup;
pub(crate) mod video_real_clip;
pub(crate) mod video_real_copy;
pub(crate) mod video_real_evidence;
pub(crate) mod video_real_identity;
pub(crate) mod video_real_job;
pub(crate) mod video_real_legacy;
pub(crate) mod video_real_reserve;
pub(crate) mod video_real_segment;
pub(crate) mod video_recovery;
pub(crate) mod video_scale;
pub(crate) mod video_segment_config;
pub(crate) mod video_segment_evidence;
pub(crate) mod video_segment_scale;
pub(crate) mod video_source_digest;
pub(crate) mod video_upscale_job;
pub(crate) mod video_upscale_segment;
pub(crate) mod video_workflow;
