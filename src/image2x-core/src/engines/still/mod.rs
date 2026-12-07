// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Still-image policy, shared execution helpers and one module per engine.

pub(crate) mod anime4k;
pub(crate) mod caffe;
pub(crate) mod converter;
pub(crate) mod devices;
pub(crate) mod gpu;
pub(crate) mod image;
pub(crate) mod outcome;
pub(crate) mod real;
pub(crate) mod realesrgan;
pub(crate) mod retry;
pub(crate) mod srmd;
pub(crate) mod waifu2x;
pub(crate) mod device_choices;
pub(crate) mod slot_choices;
