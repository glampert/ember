// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: splash.rs
// Brief: The boot splash (D-56): an image fitted into 512x192 by area averaging, 256 colours by
//        median cut, Floyd-Steinberg onto them, a CSM1-ordered PSMCT32 CLUT, written as
//        <stem>.splash.cpp/.hpp.
// ================================================================================================

use crate::decode::Rgba;
use crate::emit::{self, Sources};
use crate::{quantize, resample};
use anyhow::Result;
use std::fmt::Write as _;
use std::path::Path;

/// The splash's size (engine/renderer/splash.hpp's kSplashWidth and kSplashHeight) and colours.
pub const WIDTH: usize = 512;
pub const HEIGHT: usize = 192;
pub const COLOURS: usize = 256;

/// A baked splash: an index a pixel, the palette, and the palette as the GS's CLUT.
pub struct Baked {
    pub indices: Vec<u8>,
    pub palette: Vec<[u8; 3]>,
    pub clut: Vec<u32>,
}

/// The image fitted over `background`, quantised and dithered.
pub fn bake(image: &Rgba, background: [u8; 3]) -> Baked {
    let picture = resample::fit(image, WIDTH, HEIGHT, background);
    let palette = quantize::median_cut(&picture, COLOURS);
    let indices = quantize::dither(&picture, &palette);
    let clut = quantize::gs_clut(&palette);
    Baked {
        indices,
        palette,
        clut,
    }
}

/// What the generated files hold.
pub struct Splash<'a> {
    /// The symbol is `ember::splash::k<name>`.
    pub name: &'a str,
    /// The files are `<stem>.splash.cpp` and `<stem>.splash.hpp`.
    pub stem: &'a str,
    /// The PNG's file name, for the banner.
    pub image: &'a str,
    pub width: usize,
    pub height: usize,
    pub indices: &'a [u8],
    /// PSMCT32 entries in CSM1 order (quantize::gs_clut).
    pub clut: &'a [u32],
    pub background: [u8; 3],
}

/// The C++ declaration and definition of the splash, aligned for DMA (64 bytes, a D-cache line).
pub fn sources(splash: &Splash) -> Sources {
    let symbol = format!("k{}", splash.name);
    let Splash {
        stem,
        image,
        width,
        height,
        ..
    } = *splash;

    let mut header = emit::banner(&format!("{stem}.splash.hpp"), image);
    let _ = write!(
        header,
        "#pragma once\n\
         \n\
         #include \"ember/engine/renderer/splash.hpp\"\n\
         \n\
         namespace ember::splash\n\
         {{\n\
         extern const renderer::SplashImage {symbol};\n\
         }} // namespace ember::splash\n"
    );

    let [r, g, b] = splash.background;
    let mut source = emit::banner(&format!("{stem}.splash.cpp"), image);
    let _ = write!(
        source,
        "\n\
         #include \"splash/{stem}.splash.hpp\"\n\
         \n\
         namespace ember::splash\n\
         {{\n\
         namespace\n\
         {{\n\
         \n\
         static_assert(renderer::kSplashWidth == {width} && renderer::kSplashHeight == {height}, \"the splash size changed: rebake\");\n\
         \n\
         alignas(64) const u8 kIndices[{}] = {{\n\
         {}}};\n\
         \n\
         alignas(64) const u32 kPalette[{}] = {{\n\
         {}}};\n\
         \n\
         }} // namespace\n\
         \n\
         const renderer::SplashImage {symbol} = {{ kIndices, kPalette, Color{{ {r}, {g}, {b}, kColorAlphaOpaque }} }};\n\
         \n\
         }} // namespace ember::splash\n",
        splash.indices.len(),
        emit::hex_rows(splash.indices, 32, 2),
        splash.clut.len(),
        emit::hex_rows(splash.clut, 8, 8),
    );

    Sources { header, source }
}

/// Writes `<stem>.splash.hpp` and `<stem>.splash.cpp` into `dir`.
pub fn write_sources(dir: &Path, splash: &Splash) -> Result<()> {
    emit::write_sources(dir, splash.stem, "splash", &sources(splash))
}

/// The quantised picture as an RGB PNG.
pub fn write_preview(path: &Path, baked: &Baked) -> Result<()> {
    let rgb: Vec<u8> = baked
        .indices
        .iter()
        .flat_map(|&i| baked.palette[usize::from(i)])
        .collect();
    emit::write_preview(path, WIDTH, HEIGHT, &rgb)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_size_matches_the_engine_header() {
        let path = concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/../../../engine/renderer/splash.hpp"
        );
        let header = std::fs::read_to_string(path).unwrap();
        assert!(
            header.contains(&format!("kSplashWidth = {WIDTH};")),
            "kSplashWidth is not {WIDTH}"
        );
        assert!(
            header.contains(&format!("kSplashHeight = {HEIGHT};")),
            "kSplashHeight is not {HEIGHT}"
        );
    }

    #[test]
    fn the_generated_cpp_names_its_arrays_and_symbol() {
        let indices: Vec<u8> = (0..40).collect();
        let clut: Vec<u32> = (0..9).map(|i| 0x8000_0000 | i).collect();
        let text = sources(&Splash {
            name: "MyGame",
            stem: "my_game",
            image: "art.png",
            width: 8,
            height: 5,
            indices: &indices,
            clut: &clut,
            background: [1, 2, 3],
        });

        assert!(text.header.contains("// File: my_game.splash.hpp\n"));
        assert!(
            text.header
                .contains("extern const renderer::SplashImage kMyGame;\n")
        );
        assert!(
            text.source
                .contains("#include \"splash/my_game.splash.hpp\"\n")
        );
        assert!(
            text.source
                .contains("kSplashWidth == 8 && renderer::kSplashHeight == 5")
        );
        assert!(
            text.source
                .contains("alignas(64) const u8 kIndices[40] = {\n    0x00, 0x01,")
        );
        // 32 indices a row, then the remaining 8.
        assert!(
            text.source
                .contains("0x1F,\n    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,\n};\n")
        );
        assert!(
            text.source
                .contains("alignas(64) const u32 kPalette[9] = {\n    0x80000000,")
        );
        assert!(text.source.contains("0x80000007,\n    0x80000008,\n};\n"));
        assert!(text.source.contains(
            "const renderer::SplashImage kMyGame = { kIndices, kPalette, Color{ 1, 2, 3, kColorAlphaOpaque } };"
        ));
    }
}
