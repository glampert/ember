// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: parse.rs
// Brief: Bitmap font sources: BDF (Glyph Bitmap Distribution Format 2.1) and GNU Unifont hex, read
//        into monospace cells of the printable ASCII glyphs.
// ================================================================================================

use anyhow::{Context, Result, bail, ensure};

/// The glyphs baked: printable ASCII, 0x20 (space) to 0x7E (tilde).
pub const FIRST_GLYPH: u32 = 0x20;
pub const GLYPH_COUNT: u32 = 0x7F - FIRST_GLYPH;

/// A monospace font's printable ASCII glyphs, each `width` x `height` cells of lit (true) or
/// unlit pixels, row by row. A glyph the source lacks is all unlit.
pub struct Font {
    pub width: usize,
    pub height: usize,
    /// How far the pen moves for a glyph (a monospace font's width; Cozette's 6 in a 6-wide cell).
    pub advance: usize,
    pub glyphs: Vec<Vec<bool>>,
}

impl Font {
    fn blank(width: usize, height: usize) -> Self {
        Self {
            width,
            height,
            advance: width,
            glyphs: vec![vec![false; width * height]; GLYPH_COUNT as usize],
        }
    }

    fn glyph_mut(&mut self, code: u32) -> Option<&mut Vec<bool>> {
        if (FIRST_GLYPH..FIRST_GLYPH + GLYPH_COUNT).contains(&code) {
            self.glyphs.get_mut((code - FIRST_GLYPH) as usize)
        } else {
            None
        }
    }

    pub fn lit(&self, code: u32, x: usize, y: usize) -> bool {
        self.glyphs[(code - FIRST_GLYPH) as usize][y * self.width + x]
    }
}

fn numbers(line: &str, keyword: &str, count: usize) -> Result<Vec<i32>> {
    let values: Vec<i32> = line[keyword.len()..]
        .split_whitespace()
        .map(str::parse)
        .collect::<Result<_, _>>()
        .with_context(|| format!("bad {keyword} line: {line:?}"))?;
    ensure!(
        values.len() >= count,
        "{keyword} needs {count} numbers: {line:?}"
    );
    Ok(values)
}

/// One ASCII glyph as a BDF gives it: its advance (DWIDTH), its bitmap's box (BBX: width,
/// height, x and y offsets from the origin on the baseline) and rows, column 0 in bit 63.
struct BdfGlyph {
    code: u32,
    advance: i32,
    bbx: (i32, i32, i32, i32),
    rows: Vec<u64>,
}

/// A BDF font. The cell is sized from the ASCII glyphs alone, not FONTBOUNDINGBOX (which covers
/// every glyph the font has: Cozette's wide symbols make it 13 x 15 for 6 x 13 letters): as wide
/// as the widest advance or bitmap, as tall as FONT_ASCENT + FONT_DESCENT. Each bitmap sits on the
/// baseline: rows from the cell's top at ascent - (y offset + height).
pub fn parse_bdf(text: &str) -> Result<Font> {
    let mut lines = text.lines().map(str::trim);
    let mut bounding_box = None; // (width, height, x offset, y offset)
    let mut ascent = None;
    let mut descent = None;
    let mut glyphs = Vec::new();

    while let Some(line) = lines.next() {
        if line.starts_with("FONTBOUNDINGBOX ") {
            let v = numbers(line, "FONTBOUNDINGBOX", 4)?;
            ensure!(v[0] > 0 && v[1] > 0, "empty FONTBOUNDINGBOX: {line:?}");
            bounding_box = Some((v[0], v[1], v[2], v[3]));
        } else if line.starts_with("FONT_ASCENT ") {
            ascent = Some(numbers(line, "FONT_ASCENT", 1)?[0]);
        } else if line.starts_with("FONT_DESCENT ") {
            descent = Some(numbers(line, "FONT_DESCENT", 1)?[0]);
        } else if line.starts_with("STARTCHAR") {
            let mut encoding = None;
            let mut advance = None;
            let mut bbx = None;
            let mut rows = Vec::new();
            let mut in_bitmap = false;

            for line in lines.by_ref() {
                if line == "ENDCHAR" {
                    break;
                }
                if in_bitmap {
                    // A row's hex digits are its width rounded up to whole bytes, leftmost pixel
                    // in the top bit: shifted up so bit 63 is column 0 whatever the width.
                    ensure!(
                        !line.is_empty() && line.len() <= 16,
                        "BITMAP row {line:?} wider than 64 pixels"
                    );
                    let bits = u64::from_str_radix(line, 16)
                        .with_context(|| format!("bad BITMAP row {line:?}"))?;
                    rows.push(bits << (64 - 4 * line.len() as u32));
                } else if line.starts_with("ENCODING ") {
                    encoding = Some(numbers(line, "ENCODING", 1)?[0]);
                } else if line.starts_with("DWIDTH ") {
                    advance = Some(numbers(line, "DWIDTH", 1)?[0]);
                } else if line.starts_with("BBX ") {
                    let v = numbers(line, "BBX", 4)?;
                    bbx = Some((v[0], v[1], v[2], v[3]));
                } else if line == "BITMAP" {
                    in_bitmap = true;
                }
            }

            let (Some(code), Some(bbx)) = (encoding, bbx) else {
                bail!("a glyph without ENCODING or BBX");
            };
            let Ok(code) = u32::try_from(code) else {
                continue;
            };
            if (FIRST_GLYPH..FIRST_GLYPH + GLYPH_COUNT).contains(&code) {
                glyphs.push(BdfGlyph {
                    code,
                    advance: advance.unwrap_or(bbx.0),
                    bbx,
                    rows,
                });
            }
        }
    }

    let (box_w, box_h, _, box_y) = bounding_box.context("no FONTBOUNDINGBOX: not a BDF font")?;
    ensure!(!glyphs.is_empty(), "no ASCII glyphs in the BDF font");
    let ascent = ascent.unwrap_or(box_h + box_y);
    let descent = descent.unwrap_or(-box_y);
    ensure!(ascent > 0 && descent >= 0, "bad FONT_ASCENT/FONT_DESCENT");

    // Columns: from the leftmost bitmap (never right of the origin) to the furthest advance or
    // bitmap edge.
    let left = glyphs.iter().map(|g| g.bbx.2).min().unwrap_or(0).min(0);
    let right = glyphs
        .iter()
        .map(|g| g.advance.max(g.bbx.2 + g.bbx.0))
        .max()
        .unwrap_or(box_w);
    let width = (right - left) as usize;
    let height = (ascent + descent) as usize;
    let advance = glyphs.iter().map(|g| g.advance).max().unwrap_or(box_w) as usize;

    let mut font = Font::blank(width, height);
    font.advance = advance;
    for glyph in &glyphs {
        let (w, h, x_off, y_off) = glyph.bbx;
        let top = ascent - (y_off + h);
        let first_column = x_off - left;
        let cells = font.glyph_mut(glyph.code).expect("filtered to ASCII above");
        for (row, bits) in glyph.rows.iter().enumerate().take(h as usize) {
            for col in 0..w.min(64) {
                if bits & (1u64 << (63 - col)) == 0 {
                    continue;
                }
                let (x, y) = (first_column + col, top + row as i32);
                if (0..width as i32).contains(&x) && (0..height as i32).contains(&y) {
                    cells[y as usize * width + x as usize] = true;
                }
            }
        }
    }
    Ok(font)
}

/// A GNU Unifont hex font: `CODE:BITS` lines, 8 pixels a byte, 8 wide (16 or 32 digits: 8x8 or
/// 8x16).
pub fn parse_hex(text: &str) -> Result<Font> {
    let mut font: Option<Font> = None;
    for line in text.lines().map(str::trim).filter(|l| !l.is_empty()) {
        let (code, bits) = line
            .split_once(':')
            .with_context(|| format!("bad hex line {line:?}"))?;
        let code = u32::from_str_radix(code, 16).with_context(|| format!("bad code {code:?}"))?;
        let height = bits.len() / 2;
        ensure!(
            bits.len() % 2 == 0 && height > 0,
            "bad bitmap for {code:04X}"
        );

        // Wide (16-pixel) glyphs are not ASCII: skip them.
        if !(FIRST_GLYPH..FIRST_GLYPH + GLYPH_COUNT).contains(&code) {
            continue;
        }
        let font = font.get_or_insert_with(|| Font::blank(8, height));
        ensure!(
            font.height == height,
            "glyph {code:04X} is 8x{height}, the font 8x{}",
            font.height
        );

        let glyph = font.glyph_mut(code).expect("ASCII");
        for y in 0..height {
            let row = u8::from_str_radix(&bits[2 * y..2 * y + 2], 16)?;
            for x in 0..8 {
                glyph[y * 8 + x] = row & (0x80 >> x) != 0;
            }
        }
    }
    font.context("no ASCII glyphs in the hex font")
}

#[cfg(test)]
mod tests {
    use super::*;

    const BDF: &str = "STARTFONT 2.1\nFONTBOUNDINGBOX 4 6 0 -1\nSTARTCHAR A\nENCODING 65\nBBX 3 4 0 0\nBITMAP\n40\nA0\nE0\nA0\nENDCHAR\nSTARTCHAR g\nENCODING 103\nBBX 2 2 1 -1\nBITMAP\n40\n80\nENDCHAR\nENDFONT\n";

    #[test]
    fn bdf_places_glyphs_on_the_baseline() {
        let font = parse_bdf(BDF).unwrap();
        // The ASCII glyphs' extent: g reaches column 3 (BBX 2 wide from x 1); ascent 5, descent 1.
        assert_eq!((font.width, font.height), (3, 6));
        // Ascent 5: A's 4 rows sit on rows 1-4, its top pixel at column 1.
        assert!(!font.lit('A' as u32, 1, 0));
        assert!(font.lit('A' as u32, 1, 1));
        assert!(font.lit('A' as u32, 0, 2) && font.lit('A' as u32, 2, 2));
        // g descends one row below the baseline, one column in.
        assert!(font.lit('g' as u32, 2, 4));
        assert!(font.lit('g' as u32, 1, 5));
        // A glyph the font lacks is blank.
        assert!(!(0..6).any(|y| (0..3).any(|x| font.lit('B' as u32, x, y))));
    }

    #[test]
    fn hex_reads_rows_msb_first() {
        let font = parse_hex("0041:183C66667E666600\n4E00:0000000000000000000000000000000000000000000000000000000000000000\n").unwrap();
        assert_eq!((font.width, font.height), (8, 8));
        assert!(font.lit('A' as u32, 3, 0) && font.lit('A' as u32, 4, 0));
        assert!(!font.lit('A' as u32, 2, 0));
        assert!(font.lit('A' as u32, 1, 2));
    }
}
