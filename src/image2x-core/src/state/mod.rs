// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Settings, queue, progress, finish actions and journals.

pub(crate) mod boot_identity;
pub(crate) mod current_progress;
pub mod finish_action;
pub mod finish_gate;
pub mod finish_guard;
pub(crate) mod finish_legacy;
pub(crate) mod finish_recovery;
pub(crate) mod finish_transaction;
pub(crate) mod progress_watch;
pub(crate) mod qt_ini;
pub(crate) mod queue;
pub mod queue_driver;
pub mod queue_progress;
pub mod queue_slots;
pub mod resolution_state;
pub mod settings_document;
pub mod settings_policy;
pub(crate) mod settings_store;
pub(crate) mod ui_progress;
