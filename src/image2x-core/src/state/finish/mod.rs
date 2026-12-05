// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Finish action, its exclusive gate, the supervising guard and their journals.

pub mod action;
pub mod gate;
pub mod guard;
pub(crate) mod legacy;
pub(crate) mod recovery;
pub(crate) mod transaction;
