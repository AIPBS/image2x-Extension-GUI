// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Component downloads, extraction and installation phases.

pub mod component_install;
pub(crate) mod install_caffe;
pub(crate) mod install_nonfree;
pub(crate) mod install_public;
pub(crate) mod install_source;
pub(crate) mod installer_manifest;
pub(crate) mod installer_support;
pub(crate) mod network_service;
