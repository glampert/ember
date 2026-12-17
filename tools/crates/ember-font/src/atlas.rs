// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: atlas.rs
// Brief: A font's glyphs in an 8-bit indexed atlas: up to 16 a row, as many as make the smallest
//        atlas, each in a cell one pixel larger both ways when the shadow is on, the atlas a power
//        of two at least 128 wide (PSMT8's TBW is even).
// ================================================================================================

use crate::parse::{FIRST_GLYPH, Font, GLYPH_COUNT};

/// The most glyphs a row of the atlas holds.
pub const MAX_COLUMNS: usize = 16;

/// Palette indices.
pub const TRANSPARENT: u8 = 0;
pub const GLYPH: u8 = 1;
pub const SHADOW: u8 = 2;

pub struct Atlas {
    pub width: usize,
    pub height: usize,
    /// A glyph's cell in the atlas: the font's cell, plus the shadow's pixel right and down.
    pub cell_width: usize,
    pub cell_height: usize,
    /// Glyphs a row.
    pub columns: usize,
    pub indices: Vec<u8>,
}

fn power_of_two(value: usize, at_least: usize) -> usize {
    value.max(at_least).next_power_of_two()
}

/// The atlas's size for `columns` glyphs a row.
fn size(columns: usize, cell_width: usize, cell_height: usize) -> (usize, usize) {
    let rows = (GLYPH_COUNT as usize).div_ceil(columns);
    (
        power_of_two(columns * cell_width, 128),
        power_of_two(rows * cell_height, 8),
    )
}

/// The column count giving the smallest atlas; of equal ones, the most columns. Terminus 16 with
/// its shadow (9 x 17 cells) takes 14 columns, 128 x 128, where 16 would make it 256 x 128.
fn best_columns(cell_width: usize, cell_height: usize) -> usize {
    let area = |columns| {
        let (w, h) = size(columns, cell_width, cell_height);
        w * h
    };
    (1..=MAX_COLUMNS)
        .rev()
        .min_by_key(|&columns| area(columns))
        .unwrap_or(MAX_COLUMNS)
}

/// The glyphs (and with `shadow`, a black copy of each one pixel right and down, under it) in
/// cells of the atlas, glyph `c` at column (c - 0x20) % columns, row (c - 0x20) / columns.
pub fn build(font: &Font, shadow: bool) -> Atlas {
    let extra = usize::from(shadow);
    let cell_width = font.width + extra;
    let cell_height = font.height + extra;
    let columns = best_columns(cell_width, cell_height);
    let (width, height) = size(columns, cell_width, cell_height);
    let mut indices = vec![TRANSPARENT; width * height];

    for glyph in 0..GLYPH_COUNT {
        let code = FIRST_GLYPH + glyph;
        let x0 = (glyph as usize % columns) * cell_width;
        let y0 = (glyph as usize / columns) * cell_height;
        for y in 0..font.height {
            for x in 0..font.width {
                if !font.lit(code, x, y) {
                    continue;
                }
                indices[(y0 + y) * width + x0 + x] = GLYPH;
                if shadow {
                    let at = (y0 + y + 1) * width + x0 + x + 1;
                    if indices[at] == TRANSPARENT {
                        indices[at] = SHADOW;
                    }
                }
            }
        }
    }

    Atlas {
        width,
        height,
        cell_width,
        cell_height,
        columns,
        indices,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::parse::parse_hex;

    fn font() -> Font {
        // 'A' with its top-left pixel lit (and one beside it), and '!' with one.
        parse_hex("0041:C000000000000000\n0021:8000000000000000\n").unwrap()
    }

    #[test]
    fn glyphs_land_in_their_cells() {
        let atlas = build(&font(), false);
        assert_eq!((atlas.width, atlas.height), (128, 64)); // 16 x 8 wide, 6 rows of 8, powers of two
        assert_eq!((atlas.cell_width, atlas.cell_height), (8, 8));
        assert_eq!(atlas.columns, 16); // 12 would make the same size: the most columns wins

        // '!' is glyph 1: column 1, row 0. 'A' is glyph 33: column 1, row 2.
        assert_eq!(atlas.indices[8], GLYPH);
        assert_eq!(atlas.indices[16 * 128 + 8], GLYPH);
        assert_eq!(atlas.indices[16 * 128 + 9], GLYPH);
        assert_eq!(atlas.indices[16 * 128 + 10], TRANSPARENT);
    }

    #[test]
    fn shadow_sits_one_pixel_right_and_down_under_the_glyph() {
        let atlas = build(&font(), true);
        assert_eq!((atlas.cell_width, atlas.cell_height), (9, 9));
        // 16 columns of 9 would be 144, so 256 wide; 14 fit 128 in 7 rows of 9 (64 high).
        assert_eq!(atlas.columns, 14);
        assert_eq!((atlas.width, atlas.height), (128, 64));

        // 'A' is glyph 33: column 5, row 2 of 9-pixel cells, (45, 18). Its pixels at x 45 and 46.
        let at = |x: usize, y: usize| atlas.indices[y * atlas.width + x];
        assert_eq!(at(45, 18), GLYPH);
        assert_eq!(at(46, 18), GLYPH);
        assert_eq!(at(46, 19), SHADOW);
        assert_eq!(at(47, 19), SHADOW);
        assert_eq!(at(45, 19), TRANSPARENT);
    }

    #[test]
    fn deterministic() {
        assert_eq!(build(&font(), true).indices, build(&font(), true).indices);
    }
}
