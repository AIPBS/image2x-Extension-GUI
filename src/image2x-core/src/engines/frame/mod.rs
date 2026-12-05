// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Frame interpolation jobs, planning and per-pass supervision.

pub mod job;
pub(crate) mod pass;
pub mod plan;
pub(crate) mod request;
pub(crate) mod workflow;
