// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! File discovery, deletion, movement, replacement and naming.

pub(crate) mod discovery;
pub(crate) mod naming;
pub(crate) mod operation;
pub(crate) mod outcome;
pub(crate) mod service;

pub(crate) use discovery as file_discovery;
pub(crate) use naming as file_naming;
pub(crate) use operation::replace as file_replace;
pub(crate) use operation::{delete as file_delete, movement as file_movement};
pub(crate) use outcome as file_outcome;
pub(crate) use service as file_service;
