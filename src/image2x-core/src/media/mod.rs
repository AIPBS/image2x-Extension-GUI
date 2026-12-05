// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Video, GIF, APNG and animation workflows with segmenting and caches.

pub(crate) mod animation;
pub(crate) mod apng;
pub(crate) mod gif;
pub(crate) mod video;

// Flat names still referenced by modules outside `media`. Delete these once
// those callers use the nested paths.
pub(crate) use self::animation::engine as animation_engine;
pub(crate) use self::animation::flow as animation_flow;
pub(crate) use self::video::interpolation::workflow as video_workflow;
pub(crate) use self::video::job_progress as video_job_progress;
pub(crate) use self::video::media as video_media;
pub(crate) use self::video::orchestration as video_orchestration;
pub(crate) use self::video::output::assembly as video_assembly;
pub(crate) use self::video::policy as video_policy;
pub(crate) use self::video::prepare::job as video_prepare;
pub(crate) use self::video::prepare::media as video_prepare_media;
pub(crate) use self::video::real::job as video_real_job;
pub(crate) use self::video::scale as video_scale;
pub(crate) use self::video::segment::progress as video_progress;
pub(crate) use self::video::upscale::job as video_upscale_job;
