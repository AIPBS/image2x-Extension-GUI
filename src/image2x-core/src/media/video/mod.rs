// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Video preparation, stage orchestration, upscaling, interpolation and output.

pub(crate) mod cache;
pub(crate) mod interpolation;
pub(crate) mod job_progress;
pub(crate) mod media;
pub(crate) mod orchestration;
pub(crate) mod output;
pub(crate) mod plan;
pub(crate) mod policy;
pub(crate) mod prepare;
pub(crate) mod real;
pub(crate) mod scale;
pub(crate) mod segment;
pub(crate) mod terminal;
pub(crate) mod upscale;
