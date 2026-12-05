//! APNG compositing and exact frame-timing assembly using the installed PNG codec.
use std::fs::File;
use std::io::{BufReader, BufWriter, Write};
use std::path::Path;
use std::time::Instant;

use crate::ipc::cancel::frames::Cancellation;
use crate::media::apng::metadata::Metadata;

fn check(cancel: &Cancellation, deadline: Instant) -> Result<(), String> {
    if cancel.is_cancelled() {
        return Err("APNG processing cancelled".into());
    }
    if Instant::now() >= deadline {
        return Err("APNG processing timed out".into());
    }
    Ok(())
}

fn bytes(size: usize) -> Result<Vec<u8>, String> {
    let mut data = Vec::new();
    data.try_reserve_exact(size)
        .map_err(|e| format!("APNG buffer: {e}"))?;
    data.resize(size, 0);
    Ok(data)
}

fn decoder(path: &Path) -> Result<png::Reader<BufReader<File>>, String> {
    let file = File::open(path).map_err(|e| format!("PNG open: {e}"))?;
    let mut decoder = png::Decoder::new(BufReader::new(file));
    decoder.set_transformations(png::Transformations::EXPAND);
    decoder.set_ignore_iccp_chunk(true);
    decoder
        .read_info()
        .map_err(|e| format!("PNG metadata: {e}"))
}

/// Keep ICC only when it describes the RGB samples emitted by this pipeline.
pub(crate) fn compatible_profile(path: &Path, metadata: &mut Metadata) {
    if !metadata.colors.iter().any(|color| color.kind == *b"iCCP") {
        return;
    }
    let profile_is_rgb = File::open(path)
        .ok()
        .and_then(|file| png::Decoder::new(BufReader::new(file)).read_info().ok())
        .and_then(|reader| {
            reader.info().icc_profile.as_ref().map(|profile| {
                profile.len() >= 128 && &profile[36..40] == b"acsp" && &profile[16..20] == b"RGB "
            })
        })
        .unwrap_or(false);
    if !profile_is_rgb {
        metadata.colors.retain(|color| color.kind != *b"iCCP");
        metadata.dropped_metadata = true;
    }
}

fn rgba(data: &[u8], info: &png::OutputInfo, stride: usize) -> Result<Vec<u16>, String> {
    let components = match info.color_type {
        png::ColorType::Grayscale => 1,
        png::ColorType::GrayscaleAlpha => 2,
        png::ColorType::Rgb => 3,
        png::ColorType::Rgba => 4,
        png::ColorType::Indexed => return Err("unexpanded PNG palette".into()),
    };
    let sample_bytes = match info.bit_depth {
        png::BitDepth::Eight => 1,
        png::BitDepth::Sixteen => 2,
        _ => return Err("unsupported expanded PNG sample depth".into()),
    };
    let pixels = (info.width as usize)
        .checked_mul(info.height as usize)
        .ok_or("PNG dimensions overflow")?;
    let samples = pixels.checked_mul(4).ok_or("PNG size overflow")?;
    let mut output = Vec::new();
    output
        .try_reserve_exact(samples)
        .map_err(|e| format!("PNG pixel buffer: {e}"))?;
    for y in 0..info.height as usize {
        for x in 0..info.width as usize {
            let start = y
                .checked_mul(stride)
                .and_then(|v| v.checked_add(x * components * sample_bytes))
                .ok_or("PNG row overflow")?;
            let end = start
                .checked_add(components * sample_bytes)
                .ok_or("PNG row overflow")?;
            let pixel = data.get(start..end).ok_or("incomplete PNG pixel data")?;
            let sample = |n: usize| -> u16 {
                if sample_bytes == 1 {
                    u16::from(pixel[n]) * 257
                } else {
                    u16::from_be_bytes([pixel[n * 2], pixel[n * 2 + 1]])
                }
            };
            let (r, g, b, a) = match info.color_type {
                png::ColorType::Grayscale => (sample(0), sample(0), sample(0), u16::MAX),
                png::ColorType::GrayscaleAlpha => (sample(0), sample(0), sample(0), sample(1)),
                png::ColorType::Rgb => (sample(0), sample(1), sample(2), u16::MAX),
                png::ColorType::Rgba => (sample(0), sample(1), sample(2), sample(3)),
                png::ColorType::Indexed => return Err("unexpanded PNG palette".into()),
            };
            output.extend([r, g, b, a]);
        }
    }
    Ok(output)
}

fn serialized(pixels: &[u16], depth: png::BitDepth) -> Result<Vec<u8>, String> {
    let size = pixels
        .len()
        .checked_mul(if depth == png::BitDepth::Sixteen {
            2
        } else {
            1
        })
        .ok_or("PNG output size overflow")?;
    let mut data = Vec::new();
    data.try_reserve_exact(size)
        .map_err(|e| format!("PNG output buffer: {e}"))?;
    for value in pixels {
        if depth == png::BitDepth::Sixteen {
            data.extend(value.to_be_bytes());
        } else {
            data.push(((u32::from(*value) + 128) / 257) as u8);
        }
    }
    Ok(data)
}

/// Attach a 16-bit opacity mask without reducing the scaled RGB samples.
pub(crate) fn restore_16bit(scaled: &Path, mask: &Path, output: &Path) -> Result<(), String> {
    let mut image = decoder(scaled)?;
    let width = image.info().width;
    let height = image.info().height;
    let mut image_bytes = bytes(image.output_buffer_size())?;
    let image_info = image
        .next_frame(&mut image_bytes)
        .map_err(|e| format!("scaled APNG frame: {e}"))?;
    if image_info.bit_depth != png::BitDepth::Sixteen {
        return Err("scaled APNG frame is not 16-bit".into());
    }
    let mut pixels = rgba(&image_bytes, &image_info, image_info.line_size)?;
    let mut alpha = decoder(mask)?;
    let mut alpha_bytes = bytes(alpha.output_buffer_size())?;
    let alpha_info = alpha
        .next_frame(&mut alpha_bytes)
        .map_err(|e| format!("APNG opacity mask: {e}"))?;
    if alpha_info.bit_depth != png::BitDepth::Sixteen
        || alpha_info.width != width
        || alpha_info.height != height
    {
        return Err("APNG opacity mask is not 16-bit or has incorrect dimensions".into());
    }
    let mask_pixels = rgba(&alpha_bytes, &alpha_info, alpha_info.line_size)?;
    for (pixel, mask) in pixels
        .as_chunks_mut::<4>()
        .0
        .iter_mut()
        .zip(mask_pixels.as_chunks::<4>().0)
    {
        pixel[3] = mask[0];
    }
    let file = File::create(output).map_err(|e| format!("APNG restored frame: {e}"))?;
    let mut encoder = png::Encoder::new(BufWriter::new(file), width, height);
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(png::BitDepth::Sixteen);
    let mut writer = encoder
        .write_header()
        .map_err(|e| format!("APNG restored frame: {e}"))?;
    writer
        .write_image_data(&serialized(&pixels, png::BitDepth::Sixteen)?)
        .map_err(|e| format!("APNG restored frame: {e}"))?;
    writer
        .finish()
        .map_err(|e| format!("APNG restored frame: {e}"))
}

fn write_colors<W: Write>(writer: &mut png::Writer<W>, metadata: &Metadata) -> Result<(), String> {
    for color in &metadata.colors {
        writer
            .write_chunk(png::chunk::ChunkType(color.kind), &color.data)
            .map_err(|e| format!("APNG color metadata: {e}"))?;
    }
    Ok(())
}

fn write_frame(
    path: &Path,
    width: u32,
    height: u32,
    depth: png::BitDepth,
    pixels: &[u16],
    metadata: &Metadata,
) -> Result<(), String> {
    let file = File::create(path).map_err(|e| format!("APNG frame output: {e}"))?;
    let mut encoder = png::Encoder::new(BufWriter::new(file), width, height);
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(depth);
    let mut writer = encoder
        .write_header()
        .map_err(|e| format!("PNG encoder: {e}"))?;
    write_colors(&mut writer, metadata)?;
    writer
        .write_image_data(&serialized(pixels, depth)?)
        .map_err(|e| format!("PNG frame encoding: {e}"))?;
    writer
        .finish()
        .map_err(|e| format!("PNG frame finish: {e}"))
}

fn blend(destination: &mut [u16], source: &[u16]) {
    let sa = u64::from(source[3]);
    let da = u64::from(destination[3]);
    let inverse = 65535 - sa;
    let alpha = sa * 65535 + da * inverse;
    if alpha == 0 {
        destination.fill(0);
        return;
    }
    for channel in 0..3 {
        let color = u64::from(source[channel]) * sa * 65535
            + u64::from(destination[channel]) * da * inverse;
        destination[channel] = ((color + alpha / 2) / alpha) as u16;
    }
    destination[3] = ((alpha + 32767) / 65535) as u16;
}

/// Decode the fallback separately, then composite animation on a transparent canvas.
pub(crate) fn extract(
    path: &Path,
    folder: &Path,
    metadata: &Metadata,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    let mut reader = decoder(path)?;
    if reader.info().width != metadata.width
        || reader.info().height != metadata.height
        || reader
            .info()
            .animation_control
            .as_ref()
            .map(|value| value.num_frames as usize)
            != Some(metadata.delays.len())
        || reader.info().frame_control.is_some() != metadata.default_is_frame
    {
        return Err("APNG metadata changed during decoding".into());
    }
    let depth = match reader.output_color_type().1 {
        png::BitDepth::Sixteen => png::BitDepth::Sixteen,
        _ => png::BitDepth::Eight,
    };
    let mut decoded = bytes(reader.output_buffer_size())?;
    let count = (metadata.width as usize)
        .checked_mul(metadata.height as usize)
        .and_then(|v| v.checked_mul(4))
        .ok_or("APNG canvas overflow")?;
    let mut canvas = Vec::new();
    canvas
        .try_reserve_exact(count)
        .map_err(|e| format!("APNG canvas: {e}"))?;
    canvas.resize(count, 0u16);
    if !metadata.default_is_frame {
        check(cancel, deadline)?;
        let fallback = reader
            .next_frame(&mut decoded)
            .map_err(|e| format!("APNG default image: {e}"))?;
        let pixels = rgba(&decoded, &fallback, fallback.line_size)?;
        write_frame(
            &folder.join("00000001.png"),
            metadata.width,
            metadata.height,
            depth,
            &pixels,
            metadata,
        )?;
    }
    for (index, delay) in metadata.delays.iter().enumerate() {
        check(cancel, deadline)?;
        let frame = reader
            .next_frame(&mut decoded)
            .map_err(|e| format!("APNG frame: {e}"))?;
        let control = reader
            .info()
            .frame_control
            .ok_or("APNG frame control is missing")?;
        if (control.delay_num, control.delay_den) != *delay
            || frame.width != control.width
            || frame.height != control.height
            || control
                .x_offset
                .checked_add(control.width)
                .is_none_or(|end| end > metadata.width)
            || control
                .y_offset
                .checked_add(control.height)
                .is_none_or(|end| end > metadata.height)
        {
            return Err("APNG frame metadata changed during decoding".into());
        }
        let stride = if reader.info().interlaced {
            reader.output_line_size(metadata.width)
        } else {
            frame.line_size
        };
        let pixels = rgba(&decoded, &frame, stride)?;
        let previous = if control.dispose_op == png::DisposeOp::Previous {
            let mut saved = Vec::new();
            saved
                .try_reserve_exact(canvas.len())
                .map_err(|e| format!("APNG previous frame: {e}"))?;
            saved.extend_from_slice(&canvas);
            Some(saved)
        } else {
            None
        };
        for y in 0..control.height as usize {
            check(cancel, deadline)?;
            for x in 0..control.width as usize {
                let dst = ((y + control.y_offset as usize) * metadata.width as usize
                    + x
                    + control.x_offset as usize)
                    * 4;
                let src = (y * control.width as usize + x) * 4;
                if control.blend_op == png::BlendOp::Source {
                    canvas[dst..dst + 4].copy_from_slice(&pixels[src..src + 4]);
                } else {
                    blend(&mut canvas[dst..dst + 4], &pixels[src..src + 4]);
                }
            }
        }
        let number = index + 1 + usize::from(!metadata.default_is_frame);
        write_frame(
            &folder.join(format!("{number:08}.png")),
            metadata.width,
            metadata.height,
            depth,
            &canvas,
            metadata,
        )?;
        match control.dispose_op {
            png::DisposeOp::None => {}
            png::DisposeOp::Previous => {
                if let Some(previous) = previous {
                    canvas = previous;
                }
            }
            png::DisposeOp::Background => {
                for y in 0..control.height as usize {
                    let start = ((y + control.y_offset as usize) * metadata.width as usize
                        + control.x_offset as usize)
                        * 4;
                    canvas[start..start + control.width as usize * 4].fill(0);
                }
            }
        }
    }
    reader.finish().map_err(|e| format!("APNG end: {e}"))?;
    Ok(())
}

/// Encode full-frame animation without merging frames or changing delay fractions.
pub(crate) fn assemble(
    folder: &Path,
    output: &Path,
    metadata: &Metadata,
    deadline: Instant,
    cancel: &Cancellation,
) -> Result<(), String> {
    let first = folder.join("00000001.png");
    let first_reader = decoder(&first)?;
    let width = first_reader.info().width;
    let height = first_reader.info().height;
    let mut depth = match first_reader.output_color_type().1 {
        png::BitDepth::Sixteen => png::BitDepth::Sixteen,
        _ => png::BitDepth::Eight,
    };
    drop(first_reader);
    let count = metadata.delays.len() + usize::from(!metadata.default_is_frame);
    for index in 1..count {
        check(cancel, deadline)?;
        let reader = decoder(&folder.join(format!("{:08}.png", index + 1)))?;
        if reader.output_color_type().1 == png::BitDepth::Sixteen {
            depth = png::BitDepth::Sixteen;
        }
    }
    let file = File::create(output).map_err(|e| format!("APNG output: {e}"))?;
    let mut encoder = png::Encoder::new(BufWriter::new(file), width, height);
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(depth);
    encoder
        .set_animated(
            metadata
                .delays
                .len()
                .try_into()
                .map_err(|_| "too many APNG frames")?,
            0,
        )
        .map_err(|e| format!("APNG animation: {e}"))?;
    if !metadata.default_is_frame {
        encoder
            .set_sep_def_img(true)
            .map_err(|e| format!("APNG default image: {e}"))?;
    }
    let mut writer = encoder
        .write_header()
        .map_err(|e| format!("APNG header: {e}"))?;
    write_colors(&mut writer, metadata)?;
    for index in 0..count {
        check(cancel, deadline)?;
        let mut reader = decoder(&folder.join(format!("{:08}.png", index + 1)))?;
        if reader.info().width != width || reader.info().height != height {
            return Err("scaled APNG frame dimensions differ".into());
        }
        let mut data = bytes(reader.output_buffer_size())?;
        let frame = reader
            .next_frame(&mut data)
            .map_err(|e| format!("scaled APNG frame: {e}"))?;
        let pixels = rgba(&data, &frame, frame.line_size)?;
        if metadata.default_is_frame || index > 0 {
            let delay_index = index - usize::from(!metadata.default_is_frame);
            let (numerator, denominator) = metadata.delays[delay_index];
            writer
                .set_frame_delay(numerator, denominator)
                .map_err(|e| format!("APNG timing: {e}"))?;
        }
        writer
            .write_image_data(&serialized(&pixels, depth)?)
            .map_err(|e| format!("APNG frame: {e}"))?;
    }
    writer.finish().map_err(|e| format!("APNG finish: {e}"))
}
