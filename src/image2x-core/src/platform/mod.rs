// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! OS-specific helpers and platform-only entry points.
//
// `finish_disconnect` is declared by the binary, not by this crate module, so it
// is pulled in there with `#[path]`.

pub(crate) mod finish;

pub(crate) use finish::{seccomp as finish_seccomp, unix as finish_unix};
