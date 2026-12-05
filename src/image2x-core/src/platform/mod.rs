// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! OS-specific helpers and platform-only entry points.
//
// `finish_disconnect` and `transport_windows` are declared by the binary, not by
// this crate module, so they are pulled in there with `#[path]`.

pub(crate) mod compatibility_windows;
pub(crate) mod finish_seccomp;
pub(crate) mod finish_unix;
#[cfg(windows)]
pub(crate) mod windows_job;
