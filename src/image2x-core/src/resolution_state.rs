//! Resolution records and replay journal for one live UI session.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};
use std::time::{SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Record {
    pub fullpath: String,
    pub height: String,
    pub width: String,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum Request {
    Snapshot,
    Lookup {
        fullpath: String,
        #[serde(default)]
        owner: Option<String>,
    },
    Apply {
        revision: u64,
        records: Vec<Record>,
        cancel: bool,
    },
    Restore {
        revision: u64,
        records: Vec<Record>,
    },
    Remove {
        fullpath: String,
    },
    RemoveMany {
        revision: u64,
        paths: Vec<String>,
    },
    Clear,
    TemporarySet {
        owner: String,
        record: Record,
    },
    TemporaryRemove {
        owner: String,
        fullpath: String,
    },
}

#[derive(Clone, Default, Deserialize, Serialize)]
