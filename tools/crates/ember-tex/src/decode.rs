// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: decode.rs
// Brief: Reads an image (PNG, JPEG or TGA, by its contents) into 8-bit RGBA pixels, on the image
//        crate.
// ================================================================================================

use anyhow::{Context, Result, ensure};

/// An image as 8-bit RGBA pixels, row by row from the top.
pub struct Rgba {
    pub width: usize,
    pub height: usize,
    pub pixels: Vec<[u8; 4]>,
}

/// Decodes an image. Every colour type comes out as RGBA8: palettes and grey expanded, an image
/// without alpha opaque, 16-bit channels reduced to 8 (the image crate's conversions).
pub fn decode(bytes: &[u8]) -> Result<Rgba> {
    let image = image::load_from_memory(bytes)
        .context("decoding the image")?
        .to_rgba8();
    let width = usize::try_from(image.width())?;
    let height = usize::try_from(image.height())?;
    ensure!(
        width > 0 && height > 0,
        "the image is empty ({width}x{height})"
    );

    let pixels = image.pixels().map(|p| p.0).collect();
    Ok(Rgba {
        width,
        height,
        pixels,
    })
}

/// Reads and decodes an image file, naming it in any error.
pub fn read(path: &std::path::Path) -> Result<Rgba> {
    let bytes = std::fs::read(path).with_context(|| format!("reading {}", path.display()))?;
    decode(&bytes).with_context(|| format!("{}", path.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn encode_png(width: u32, height: u32, colour: image::ColorType, data: &[u8]) -> Vec<u8> {
        let mut bytes = Vec::new();
        image::write_buffer_with_format(
            &mut std::io::Cursor::new(&mut bytes),
            data,
            width,
            height,
            colour,
            image::ImageFormat::Png,
        )
        .unwrap();
        bytes
    }

    #[test]
    fn rgba_png_comes_back_as_it_was() {
        let data = [1, 2, 3, 4, 250, 251, 252, 253];
        let image = decode(&encode_png(2, 1, image::ColorType::Rgba8, &data)).unwrap();
        assert_eq!((image.width, image.height), (2, 1));
        assert_eq!(image.pixels, vec![[1, 2, 3, 4], [250, 251, 252, 253]]);
    }

    #[test]
    fn rgb_and_grey_are_expanded_opaque() {
        let rgb = decode(&encode_png(1, 1, image::ColorType::Rgb8, &[9, 8, 7])).unwrap();
        assert_eq!(rgb.pixels, vec![[9, 8, 7, 255]]);
        let grey = decode(&encode_png(1, 1, image::ColorType::L8, &[42])).unwrap();
        assert_eq!(grey.pixels, vec![[42, 42, 42, 255]]);
    }

    #[test]
    fn garbage_is_an_error() {
        assert!(decode(b"not an image").is_err());
    }
}
