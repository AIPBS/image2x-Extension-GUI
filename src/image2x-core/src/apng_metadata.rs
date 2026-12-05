//! Bounded APNG chunk metadata, including fallback-image layout and exact delays.
use std::fs::File;
use std::io::{Read, Write};
use std::path::Path;

pub(crate) struct Metadata {
    pub width: u32,
    pub height: u32,
    pub delays: Vec<(u16, u16)>,
    pub default_is_frame: bool,
    pub colors: Vec<ColorChunk>,
    pub dropped_metadata: bool,
}

#[derive(PartialEq, Eq)]
pub(crate) struct ColorChunk {
    pub kind: [u8; 4],
    pub data: Vec<u8>,
}

fn be32(data: &[u8]) -> u32 {
    u32::from_be_bytes([data[0], data[1], data[2], data[3]])
}

/// Parse animation controls and retain recognized color chunks.
pub(crate) fn read(
    path: &Path,
    check: impl Fn() -> Result<(), String>,
) -> Result<Metadata, String> {
    let mut file = File::open(path).map_err(|e| format!("APNG open: {e}"))?;
    let mut signature = [0; 8];
    file.read_exact(&mut signature)
        .map_err(|e| format!("APNG signature: {e}"))?;
    if signature != *b"\x89PNG\r\n\x1a\n" {
        return Err("invalid PNG signature".into());
    }
    let mut meta = Metadata {
        width: 0,
        height: 0,
        delays: Vec::new(),
        default_is_frame: false,
        colors: Vec::new(),
        dropped_metadata: false,
    };
    let mut declared = None;
    let mut seen_idat = false;
    let mut chunk_index = 0usize;
    loop {
        check()?;
        let mut header = [0; 8];
        file.read_exact(&mut header)
            .map_err(|e| format!("APNG chunk header: {e}"))?;
        let length = be32(&header[..4]);
        let kind = &header[4..];
        let color_chunk = matches!(
            kind,
            b"gAMA" | b"cHRM" | b"sRGB" | b"iCCP" | b"cICP" | b"mDCV" | b"cLLI"
        );
        let mut color_data = Vec::new();
        if color_chunk {
            color_data
                .try_reserve_exact(length as usize)
                .map_err(|e| format!("APNG color metadata: {e}"))?;
        }
        let mut prefix = [0u8; 26];
        let mut taken = 0usize;
        let mut remaining = length as usize;
        let mut buffer = [0u8; 8192];
        while remaining > 0 {
            check()?;
            let count = remaining.min(buffer.len());
            file.read_exact(&mut buffer[..count])
                .map_err(|e| format!("APNG chunk data: {e}"))?;
            if color_chunk {
                color_data.extend_from_slice(&buffer[..count]);
            }
            let copy = count.min(prefix.len().saturating_sub(taken));
            prefix[taken..taken + copy].copy_from_slice(&buffer[..copy]);
            taken += copy;
            remaining -= count;
        }
        let mut stored_crc = [0; 4];
        file.read_exact(&mut stored_crc)
            .map_err(|e| format!("APNG chunk CRC: {e}"))?;
        if color_chunk {
            let name = [kind[0], kind[1], kind[2], kind[3]];
            meta.colors.push(ColorChunk {
                kind: name,
                data: color_data,
            });
        }
        if matches!(kind, b"sBIT" | b"bKGD" | b"eXIf") {
            meta.dropped_metadata = true;
        }
        if chunk_index == 0 && kind != b"IHDR" {
            return Err("PNG IHDR is missing".into());
        }
        match kind {
            b"IHDR" => {
                if chunk_index != 0 || length != 13 {
                    return Err("invalid PNG IHDR".into());
                }
                meta.width = be32(&prefix[0..4]);
                meta.height = be32(&prefix[4..8]);
                if meta.width == 0 || meta.height == 0 {
                    return Err("invalid PNG dimensions".into());
                }
            }
            b"acTL" => {
                if length != 8 {
                    return Err("invalid APNG animation control".into());
                }
                let count = be32(&prefix[..4]);
                if count == 0 {
                    return Err("APNG has no animation frames".into());
                }
                declared = Some(count as usize);
            }
            b"fcTL" => {
                if length != 26 {
                    return Err("invalid APNG frame control".into());
                }
                if meta.delays.is_empty() {
                    meta.default_is_frame = !seen_idat;
                }
                meta.delays
                    .try_reserve(1)
                    .map_err(|e| format!("APNG timing: {e}"))?;
                meta.delays.push((
                    u16::from_be_bytes([prefix[20], prefix[21]]),
                    u16::from_be_bytes([prefix[22], prefix[23]]),
                ));
                if declared.is_some_and(|count| meta.delays.len() > count) {
                    return Err("APNG frame count exceeds animation control".into());
                }
            }
            b"IDAT" => {
                seen_idat = true;
            }
            b"IEND" => {
                if !seen_idat || declared != Some(meta.delays.len()) {
                    return Err("incomplete APNG or mismatched frame count".into());
                }
                return Ok(meta);
            }
            _ => {}
        }
        chunk_index += 1;
    }
}

/// Keep a private decode copy without non-image metadata or interleaved ancillary chunks.
pub(crate) fn decoding_copy(
    source: &Path,
    output: &Path,
    check: impl Fn() -> Result<(), String>,
) -> Result<(), String> {
    let mut input = File::open(source).map_err(|e| format!("APNG source: {e}"))?;
    let mut output = std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(output)
        .map_err(|e| format!("APNG decoding copy: {e}"))?;
    let mut signature = [0u8; 8];
    input
        .read_exact(&mut signature)
        .map_err(|e| format!("APNG signature: {e}"))?;
    if signature != *b"\x89PNG\r\n\x1a\n" {
        return Err("invalid PNG signature".into());
    }
    output
        .write_all(&signature)
        .map_err(|e| format!("APNG decoding copy: {e}"))?;
    let mut in_frame_data = false;
    loop {
        check()?;
        let mut header = [0u8; 8];
        input
            .read_exact(&mut header)
            .map_err(|e| format!("APNG chunk header: {e}"))?;
        let size = be32(&header[..4]);
        let kind = &header[4..];
        if kind == b"fcTL" {
            in_frame_data = false;
        }
        let omit = matches!(
            kind,
            b"gAMA"
                | b"cHRM"
                | b"sRGB"
                | b"iCCP"
                | b"cICP"
                | b"mDCV"
                | b"cLLI"
                | b"sBIT"
                | b"bKGD"
                | b"eXIf"
        ) || (in_frame_data
            && kind[0].is_ascii_lowercase()
            && kind != b"fdAT"
            && kind != b"fcTL");
        if !omit {
            output
                .write_all(&header)
                .map_err(|e| format!("APNG decoding copy: {e}"))?;
        }
        let mut left = u64::from(size) + 4;
        let mut buffer = [0u8; 8192];
        while left > 0 {
            check()?;
            let count = (left as usize).min(buffer.len());
            input
                .read_exact(&mut buffer[..count])
                .map_err(|e| format!("APNG chunk data: {e}"))?;
            if !omit {
                output
                    .write_all(&buffer[..count])
                    .map_err(|e| format!("APNG decoding copy: {e}"))?;
            }
            left -= count as u64;
        }
        if kind == b"fdAT" {
            in_frame_data = true;
        }
        if kind == b"IEND" {
            break;
        }
    }
    output
        .flush()
        .map_err(|e| format!("APNG decoding copy: {e}"))
}
