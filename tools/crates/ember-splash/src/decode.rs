// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: decode.rs
// Brief: Reads a PNG of any colour type, bit depth or interlacing into 8-bit RGBA pixels.
// ================================================================================================

use anyhow::{Context, Result, bail};

/// An image as 8-bit RGBA pixels, row by row from the top.
pub struct Rgba {
    pub width: usize,
    pub height: usize,
    pub pixels: Vec<[u8; 4]>,
}

/// Decodes a PNG. The png crate expands palettes, low bit depths and tRNS transparency and
/// strips 16-bit channels to 8 (`normalize_to_color8`), so every colour type comes out as
/// grey, grey + alpha, RGB or RGBA bytes.
pub fn decode_png(bytes: &[u8]) -> Result<Rgba> {
    let mut decoder = png::Decoder::new(std::io::Cursor::new(bytes));
    decoder.set_transformations(png::Transformations::normalize_to_color8());
    let mut reader = decoder.read_info().context("reading the PNG header")?;

    let size = reader
        .output_buffer_size()
        .context("the PNG is too large to decode")?;
    let mut buffer = vec![0u8; size];
    let info = reader
        .next_frame(&mut buffer)
        .context("decoding the PNG image data")?;

    let channels = match info.color_type {
        png::ColorType::Grayscale => 1,
        png::ColorType::GrayscaleAlpha => 2,
        png::ColorType::Rgb => 3,
        png::ColorType::Rgba => 4,
        png::ColorType::Indexed => bail!("the PNG decoder left a palette image unexpanded"),
    };
    if info.bit_depth != png::BitDepth::Eight {
        bail!(
            "the PNG decoder left {:?} channels, expected 8-bit",
            info.bit_depth
        );
    }

    let width = usize::try_from(info.width)?;
    let height = usize::try_from(info.height)?;
    if width == 0 || height == 0 {
        bail!("the PNG is empty ({width}x{height})");
    }

    let mut pixels = Vec::with_capacity(width * height);
    for row in buffer.chunks_exact(info.line_size).take(height) {
        for p in row[..width * channels].chunks_exact(channels) {
            pixels.push(match channels {
                1 => [p[0], p[0], p[0], 255],
                2 => [p[0], p[0], p[0], p[1]],
                3 => [p[0], p[1], p[2], 255],
                _ => [p[0], p[1], p[2], p[3]],
            });
        }
    }
    if pixels.len() != width * height {
        bail!(
            "the PNG decoded to {} pixels, expected {}",
            pixels.len(),
            width * height
        );
    }

    Ok(Rgba {
        width,
        height,
        pixels,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn encode(
        width: u32,
        height: u32,
        colour: png::ColorType,
        depth: png::BitDepth,
        data: &[u8],
        palette: Option<(&[u8], &[u8])>,
    ) -> Vec<u8> {
        let mut out = Vec::new();
        {
            let mut encoder = png::Encoder::new(&mut out, width, height);
            encoder.set_color(colour);
            encoder.set_depth(depth);
            if let Some((plte, trns)) = palette {
                encoder.set_palette(plte.to_vec());
                encoder.set_trns(trns.to_vec());
            }
            let mut writer = encoder.write_header().unwrap();
            writer.write_image_data(data).unwrap();
        }
        out
    }

    #[test]
    fn every_colour_type_comes_out_rgba() {
        use png::{BitDepth::Eight, ColorType::*};

        let grey = decode_png(&encode(2, 1, Grayscale, Eight, &[10, 20], None)).unwrap();
        assert_eq!(grey.pixels, vec![[10, 10, 10, 255], [20, 20, 20, 255]]);

        let grey_alpha = decode_png(&encode(1, 1, GrayscaleAlpha, Eight, &[30, 40], None)).unwrap();
        assert_eq!(grey_alpha.pixels, vec![[30, 30, 30, 40]]);

        let rgb = decode_png(&encode(1, 2, Rgb, Eight, &[1, 2, 3, 4, 5, 6], None)).unwrap();
        assert_eq!((rgb.width, rgb.height), (1, 2));
        assert_eq!(rgb.pixels, vec![[1, 2, 3, 255], [4, 5, 6, 255]]);

        let rgba = decode_png(&encode(1, 1, Rgba, Eight, &[7, 8, 9, 10], None)).unwrap();
        assert_eq!(rgba.pixels, vec![[7, 8, 9, 10]]);
    }

    #[test]
    fn palettes_expand_with_their_transparency() {
        let plte = [255, 0, 0, 0, 0, 255];
        let trns = [128];
        let bytes = encode(
            2,
            1,
            png::ColorType::Indexed,
            png::BitDepth::Eight,
            &[1, 0],
            Some((&plte, &trns)),
        );
        let image = decode_png(&bytes).unwrap();
        assert_eq!(image.pixels, vec![[0, 0, 255, 255], [255, 0, 0, 128]]);
    }

    #[test]
    fn sixteen_bit_channels_keep_their_high_byte() {
        let bytes = encode(
            1,
            1,
            png::ColorType::Rgb,
            png::BitDepth::Sixteen,
            &[0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC],
            None,
        );
        assert_eq!(
            decode_png(&bytes).unwrap().pixels,
            vec![[0x12, 0x56, 0x9A, 255]]
        );
    }

    #[test]
    fn garbage_is_an_error() {
        assert!(decode_png(b"not a png").is_err());
    }
}
