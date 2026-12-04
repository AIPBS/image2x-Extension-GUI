// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

pub(crate) fn video_resolution(height: i32, width: i32) -> Result<(i32, i32, bool), &'static str> {
    if height < 0 || width < 0 {
        return Err("Video dimensions must not be negative.");
    }
    let corrected = height % 2 != 0 || width % 2 != 0;
    let height = height
        .checked_add(height % 2)
        .ok_or("Video height is too large.")?;
    let width = width
        .checked_add(width % 2)
        .ok_or("Video width is too large.")?;
    Ok((height, width, corrected))
}
