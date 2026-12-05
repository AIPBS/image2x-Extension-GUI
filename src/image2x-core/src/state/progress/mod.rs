// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Current-file progress sessions, progress watches and UI progress state.

pub(crate) mod current;
pub(crate) mod ui;
pub(crate) mod watch;

use serde_json::{json, Value};

/// A refused progress update, with the recovery the owner must perform.
#[derive(Debug, PartialEq)]
pub struct Rejection {
    pub message: String,
    /// The session state is intact; the owner may replay from its last snapshot.
    pub recover: bool,
    /// The refused update was a restore, so the owner's queue cannot be trusted.
    pub abandon: bool,
}

impl Rejection {
    pub fn recovered(message: &str) -> Self {
        Self {
            message: message.to_owned(),
            recover: true,
            abandon: false,
        }
    }

    pub fn wire_value(&self) -> Value {
        json!({
            "message": self.message,
            "recover": self.recover,
            "abandon": self.abandon,
        })
    }
}

impl From<&str> for Rejection {
    fn from(message: &str) -> Self {
        message.to_owned().into()
    }
}

impl From<String> for Rejection {
    fn from(message: String) -> Self {
        Self {
            message,
            recover: false,
            abandon: false,
        }
    }
}
