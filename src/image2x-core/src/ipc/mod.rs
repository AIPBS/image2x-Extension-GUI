// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Request and response types, the wire protocol and cancellation plumbing.

pub(crate) mod cancel;
pub mod protocol;

pub(crate) use cancel::frames as frame_cancel;
