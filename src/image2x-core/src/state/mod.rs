// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Settings, queue, progress, finish actions and journals.

pub(crate) mod boot;
mod finish;
pub(crate) mod progress;
pub(crate) mod queue;
pub mod queue_driver;
pub mod resolution;
mod settings;

// Crate-wide paths for these state modules stay available after the grouping.
pub use self::finish::{action as finish_action, gate as finish_gate, guard as finish_guard};
pub use self::queue::{progress as queue_progress, slots as queue_slots};
pub use self::resolution as resolution_state;
pub use self::settings::{document as settings_document, policy as settings_policy};

pub(crate) use self::boot as boot_identity;
pub(crate) use self::finish::{legacy as finish_legacy, transaction as finish_transaction};
pub(crate) use self::progress::{
    current as current_progress, ui as ui_progress, watch as progress_watch,
};
pub(crate) use self::settings::{qt_ini, store as settings_store};
