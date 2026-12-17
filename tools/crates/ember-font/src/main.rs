// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.rs
// Brief: ember-font command line: bakes a bitmap font (BDF or Unifont hex) into a source file
//        the renderer creates its text texture from (engine/renderer/font.hpp, D-62).
//        cmake/EmberFont.cmake runs it at build time.
// ================================================================================================

//! ember-font: a monospace bitmap font's printable ASCII glyphs as an 8-bit indexed atlas.
//!
//!   ember-font --input assets/fonts/spleen/spleen-8x16.bdf --name Spleen8x16 \
//!       --output-dir build/pc-debug/engine/font --stem spleen8x16 [--shadow] [--preview p.png]
//!
//! Writes `<stem>.font.cpp` (the indices, 64-byte aligned, a linear palette, and
//! `ember::font::k<Name>`) and `<stem>.font.hpp` (its declaration):
//!   - glyphs 0x20 to 0x7E, 16 a row, in cells of the font's bounding box (one pixel larger both
//!     ways with `--shadow`); the atlas is a power of two at least 128 wide;
//!   - palette index 0 transparent, 1 the glyph (white), 2 the shadow (black), alpha in the GS
//!     scale (0x80 = 1.0, D-61).
//!
//! The output is deterministic: the same font gives the same bytes.

mod atlas;
mod emit;
mod parse;

use anyhow::{Context, Result, ensure};
use clap::Parser;
use std::path::PathBuf;

#[derive(Parser)]
#[command(
    name = "ember-font",
    about = "Bakes a bitmap font into an Ember text texture source file"
)]
struct Cli {
    /// The font: .bdf, or .hex (GNU Unifont).
    #[arg(long)]
    input: PathBuf,
    /// The font's name, PascalCase: the symbol is ember::font::k<Name>.
    #[arg(long)]
    name: String,
    /// Where <stem>.font.cpp and .hpp go.
    #[arg(long)]
    output_dir: PathBuf,
    /// The generated files' name, snake_case.
    #[arg(long)]
    stem: String,
    /// A one-pixel black shadow right and down of every glyph.
    #[arg(long)]
    shadow: bool,
    /// Also write the atlas as this PNG.
    #[arg(long)]
    preview: Option<PathBuf>,
}

fn main() -> Result<()> {
    let cli = Cli::parse();
    ensure!(
        cli.name.starts_with(|c: char| c.is_ascii_uppercase())
            && cli.name.chars().all(|c| c.is_ascii_alphanumeric()),
        "--name must be PascalCase: {:?}",
        cli.name
    );
    ensure!(
        !cli.stem.is_empty()
            && cli
                .stem
                .chars()
                .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_'),
        "--stem must be snake_case: {:?}",
        cli.stem
    );

    let text = std::fs::read_to_string(&cli.input)
        .with_context(|| format!("reading {}", cli.input.display()))?;
    let is_hex = cli.input.extension().is_some_and(|e| e == "hex");
    let font = if is_hex {
        parse::parse_hex(&text)
    } else {
        parse::parse_bdf(&text)
    }
    .with_context(|| format!("parsing {}", cli.input.display()))?;
    ensure!(
        font.width <= 32 && font.height <= 32,
        "{}: cells up to 32 x 32",
        cli.input.display()
    );

    let atlas = atlas::build(&font, cli.shadow);
    ensure!(
        atlas.width <= 1024 && atlas.height <= 1024,
        "the atlas outgrew 1024 x 1024"
    );

    let file_name = cli
        .input
        .file_name()
        .map_or_else(String::new, |n| n.to_string_lossy().into_owned());
    let sources = emit::sources(&emit::FontOut {
        name: &cli.name,
        stem: &cli.stem,
        font: &file_name,
        atlas: &atlas,
        advance: font.advance,
        line_height: font.height,
        shadow: cli.shadow,
    });

    std::fs::create_dir_all(&cli.output_dir)
        .with_context(|| format!("creating {}", cli.output_dir.display()))?;
    let header = cli.output_dir.join(format!("{}.font.hpp", cli.stem));
    let source = cli.output_dir.join(format!("{}.font.cpp", cli.stem));
    std::fs::write(&header, sources.header)
        .with_context(|| format!("writing {}", header.display()))?;
    std::fs::write(&source, sources.source)
        .with_context(|| format!("writing {}", source.display()))?;

    if let Some(preview) = &cli.preview {
        emit::write_preview(preview, &atlas)?;
    }
    Ok(())
}
