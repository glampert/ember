// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.rs
// Brief: ember-splash command line: bakes a PNG into a boot splash source file
//        (engine/renderer/splash.hpp, D-56). cmake/EmberSplash.cmake runs it at build time.
// ================================================================================================

//! ember-splash: a fixed 512x192 8-bit palette image the PS2 uploads as a PSMT8 texture with a
//! 256-colour CLUT.
//!
//!   ember-splash --input docs/images/ember-engine-logo.png --name Ember \
//!       --output-dir build/ps2-debug/engine/splash --stem ember [--background 0,0,0] [--preview p.png]
//!
//! Writes `<stem>.splash.cpp` (the indices and palette, 64-byte aligned, and
//! `ember::splash::k<Name>`) and `<stem>.splash.hpp` (its declaration):
//!   - the PNG (any colour type and depth) is fitted into the box by area averaging on
//!     premultiplied alpha, keeping its aspect, centred, and composited onto the background;
//!   - median cut picks 256 colours, then Floyd-Steinberg dithering maps every pixel to one;
//!   - the palette is stored as the GS reads a PSMCT32 CLUT: R in the low byte, alpha 0x80 (1.0),
//!     entries in CSM1 order.
//!
//! The output is deterministic: the same PNG gives the same bytes.

mod decode;
mod emit;
mod fit;
mod quantize;

use anyhow::{Context, Result, bail, ensure};
use clap::Parser;
use std::path::PathBuf;

/// The splash size: `kSplashWidth` and `kSplashHeight` in engine/renderer/splash.hpp. The
/// generated source static_asserts them, and a test reads the header.
const WIDTH: usize = 512;
const HEIGHT: usize = 192;
const COLOURS: usize = 256;

#[derive(Parser)]
#[command(
    name = "ember-splash",
    about = "Bakes a PNG into an Ember boot splash source file"
)]
struct Cli {
    /// The PNG.
    #[arg(long)]
    input: PathBuf,
    /// The image's name, PascalCase: the symbol is ember::splash::k<Name>.
    #[arg(long)]
    name: String,
    /// Where <stem>.splash.cpp and .hpp go.
    #[arg(long)]
    output_dir: PathBuf,
    /// The generated files' name, snake_case.
    #[arg(long)]
    stem: String,
    /// r,g,b behind the image and around it.
    #[arg(long, default_value = "0,0,0")]
    background: String,
    /// Also write the quantised picture as this PNG.
    #[arg(long)]
    preview: Option<PathBuf>,
}

fn parse_colour(text: &str) -> Result<[u8; 3]> {
    let parts: Vec<&str> = text.split(',').map(str::trim).collect();
    let values: Option<Vec<u8>> = parts.iter().map(|p| p.parse::<u8>().ok()).collect();
    match values.as_deref() {
        Some(&[r, g, b]) => Ok([r, g, b]),
        _ => bail!("--background takes r,g,b from 0 to 255, not {text:?}"),
    }
}

fn is_pascal_case(name: &str) -> bool {
    name.starts_with(|c: char| c.is_ascii_uppercase())
        && name.chars().all(|c| c.is_ascii_alphanumeric())
}

fn is_snake_case(stem: &str) -> bool {
    !stem.is_empty()
        && stem
            .chars()
            .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_')
}

fn run(cli: &Cli) -> Result<()> {
    ensure!(
        is_pascal_case(&cli.name),
        "--name must be PascalCase letters and digits, not {:?}",
        cli.name
    );
    ensure!(
        is_snake_case(&cli.stem),
        "--stem must be snake_case, not {:?}",
        cli.stem
    );
    let background = parse_colour(&cli.background)?;

    let bytes =
        std::fs::read(&cli.input).with_context(|| format!("reading {}", cli.input.display()))?;
    let image = decode::decode_png(&bytes).with_context(|| format!("{}", cli.input.display()))?;

    let picture = fit::fit(&image, WIDTH, HEIGHT, background);
    let palette = quantize::median_cut(&picture, COLOURS);
    let indices = quantize::dither(&picture, &palette);
    let clut = quantize::gs_clut(&palette);

    let image_name = cli
        .input
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default();
    emit::write_sources(
        &cli.output_dir,
        &emit::Splash {
            name: &cli.name,
            stem: &cli.stem,
            image: &image_name,
            width: WIDTH,
            height: HEIGHT,
            indices: &indices,
            clut: &clut,
            background,
        },
    )?;

    if let Some(preview) = &cli.preview {
        let rgb: Vec<u8> = indices
            .iter()
            .flat_map(|&i| palette[usize::from(i)])
            .collect();
        emit::write_preview(preview, WIDTH, HEIGHT, &rgb)?;
    }
    Ok(())
}

fn main() -> std::process::ExitCode {
    let cli = Cli::parse();
    match run(&cli) {
        Ok(()) => std::process::ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("ember-splash: {error:#}");
            std::process::ExitCode::FAILURE
        }
    }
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
    fn arguments_are_checked() {
        assert_eq!(parse_colour("16, 0,32").unwrap(), [16, 0, 32]);
        assert!(parse_colour("0,0").is_err());
        assert!(parse_colour("0,0,256").is_err());
        assert!(parse_colour("a,b,c").is_err());

        assert!(is_pascal_case("MyGame2"));
        assert!(!is_pascal_case("myGame"));
        assert!(!is_pascal_case("My_Game"));
        assert!(is_snake_case("my_game2"));
        assert!(!is_snake_case("MyGame"));
        assert!(!is_snake_case(""));
    }
}
