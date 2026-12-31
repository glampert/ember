// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture.rs
// Brief: An image cooked into an `.etex` (ember-formats texture.rs, D-69): mips box-filtered on
//        premultiplied RGBA, one palette for every level, the levels written into a GS memory
//        image (ember-gs), and the PSMCT32 rectangles that upload it at any block; the palette
//        as the GS's CLUT (256 PSMCT32 words in CSM1 order). Also its fallback (the levels of
//        32 x 32 and below) and a reader for tests.
//
// The layout and rectangles are GSTX v2's (doom3-bfg-ps2 src/tools/assets/gstx_v2.cpp,
// docs/reuse.md), through ember-gs; the palette and indices are ember-tex's quantizer.
// ================================================================================================

use crate::decode::Rgba;
use crate::quantize;
use crate::resample::{Picture, average};
use anyhow::{Result, bail, ensure};
use ember_formats::common::{AssetId, FileHeader};
use ember_formats::texture::{
    FLAG_HAS_FALLBACK, FLAG_IS_FALLBACK, FLAG_NO_PALETTE, MAX_LEVELS, TexelFormat, TextureHeader,
    TextureLevel, TextureRect,
};
use ember_gs::{GsMemory, Psm, csm1, mip_layout, rectangles};

/// k-means passes at most (it stops sooner once nothing moves).
const ITERATIONS: usize = 16;
/// The base level's sides: TEX0's TW/TH reach 1024; the renderer draws from 8.
const MAX_SIZE: usize = 1024;
const MIN_SIZE: usize = 8;
/// A level smaller than this on either side ends the mips: bilinear needs levels of 8 texels.
const MIN_LEVEL: usize = 8;
/// A texture larger than this on either side has a fallback.
const FALLBACK_SIZE: usize = 32;
/// A CLUT's colours: a palette slot holds 256, whatever the format reads.
const CLUT_COLORS: usize = 256;
/// `auto` takes Indexed4 when its palette keeps the base level within this PSNR.
const INDEXED4_PSNR_DB: f64 = 40.0;

/// The format a texture is cooked to.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum FormatChoice {
    /// Rgba32 when the image has alpha; else Indexed4 if it holds 40 dB, else Indexed8.
    #[default]
    Auto,
    Indexed8,
    Indexed4,
    Rgba32,
    Rgba5551,
}

impl FormatChoice {
    pub fn parse(text: &str) -> Result<Self> {
        Ok(match text {
            "auto" => Self::Auto,
            "indexed8" => Self::Indexed8,
            "indexed4" => Self::Indexed4,
            "rgba32" => Self::Rgba32,
            "rgba5551" => Self::Rgba5551,
            _ => bail!(
                "unknown texture format `{text}` (auto, indexed8, indexed4, rgba32 or rgba5551)"
            ),
        })
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct TextureOptions {
    pub format: FormatChoice,
    pub mips: bool,
    /// The base level's width; the height keeps the aspect, to a power of two. None: the
    /// image's own size, which must be powers of two.
    pub size: Option<usize>,
}

impl Default for TextureOptions {
    fn default() -> Self {
        Self {
            format: FormatChoice::Auto,
            mips: true,
            size: None,
        }
    }
}

/// A cooked texture: its `.etex`, and its fallback's when it has one.
pub struct CookedTexture {
    pub format: TexelFormat,
    pub levels: usize,
    pub texture: Vec<u8>,
    pub fallback: Option<Vec<u8>>,
}

/// A level of the pyramid: premultiplied RGBA, 0 to 255 a channel.
struct Level {
    width: usize,
    height: usize,
    pixels: Vec<[f64; 4]>,
}

impl Level {
    /// Straight RGB (alpha divided out; a transparent texel is black).
    fn picture(&self) -> Picture {
        Picture {
            width: self.width,
            height: self.height,
            pixels: self
                .pixels
                .iter()
                .map(|p| {
                    if p[3] <= 0.0 {
                        [0.0; 3]
                    } else {
                        [p[0], p[1], p[2]].map(|c| c * 255.0 / p[3])
                    }
                })
                .collect(),
        }
    }

    fn alpha(&self, i: usize) -> u8 {
        (self.pixels[i][3] + 0.5).clamp(0.0, 255.0) as u8
    }
}

/// Every level down to 1 x 1, each the box average of the one before.
fn pyramid(image: &Rgba, width: usize, height: usize) -> Vec<Level> {
    let premultiplied: Vec<[f64; 4]> = image
        .pixels
        .iter()
        .map(|p| {
            let a = f64::from(p[3]);
            [
                f64::from(p[0]) * a / 255.0,
                f64::from(p[1]) * a / 255.0,
                f64::from(p[2]) * a / 255.0,
                a,
            ]
        })
        .collect();

    let mut levels = vec![Level {
        width,
        height,
        pixels: average(&premultiplied, image.width, image.height, width, height),
    }];
    while levels.last().is_some_and(|l| l.width > 1 || l.height > 1) {
        let last = levels.last().expect("one level at least");
        let (w, h) = ((last.width / 2).max(1), (last.height / 2).max(1));
        let pixels = average(&last.pixels, last.width, last.height, w, h);
        levels.push(Level {
            width: w,
            height: h,
            pixels,
        });
    }
    levels
}

/// The levels from `first` a texture keeps: while both sides are at least MIN_LEVEL (the first
/// always), seven at most, one without mips.
fn level_count(levels: &[Level], first: usize, mips: bool) -> usize {
    if !mips {
        return 1;
    }
    let mut count = 1;
    while count < MAX_LEVELS
        && first + count < levels.len()
        && levels[first + count].width >= MIN_LEVEL
        && levels[first + count].height >= MIN_LEVEL
    {
        count += 1;
    }
    count
}

fn psm_of(format: TexelFormat) -> Psm {
    match format {
        TexelFormat::Rgba32 => Psm::Ct32,
        TexelFormat::Indexed8 => Psm::T8,
        TexelFormat::Indexed4 => Psm::T4,
        TexelFormat::Rgba5551 => Psm::Ct16,
    }
}

fn palette_of(picture: &Picture, colors: usize) -> Vec<[u8; 3]> {
    let seed = quantize::median_cut(picture, colors);
    quantize::kmeans(picture, &seed, ITERATIONS)
}

/// PSNR in dB of the picture at its palette's nearest colours.
fn psnr(picture: &Picture, palette: &[[u8; 3]]) -> f64 {
    let mse = quantize::squared_error(picture, palette) / (picture.pixels.len() * 3) as f64;
    if mse <= 0.0 {
        f64::INFINITY
    } else {
        10.0 * (255.0 * 255.0 / mse).log10()
    }
}

/// 0..255 alpha in the GS's scale (0x80 = 1.0).
fn gs_alpha(alpha: u8) -> u32 {
    (u32::from(alpha) * 128 + 127) / 255
}

fn five_bits(value: f64) -> u32 {
    let v = (value + 0.5).clamp(0.0, 255.0) as u32;
    (v * 31 + 127) / 255
}

/// Each texel of `level` as the GS unit its format stores.
fn texel_units(level: &Level, format: TexelFormat, palette: &[[u8; 3]]) -> Vec<u32> {
    let picture = level.picture();
    match format {
        TexelFormat::Indexed8 | TexelFormat::Indexed4 => {
            quantize::nearest_indices(&picture, palette)
                .into_iter()
                .map(u32::from)
                .collect()
        }
        TexelFormat::Rgba32 => picture
            .pixels
            .iter()
            .enumerate()
            .map(|(i, p)| {
                let [r, g, b] = p.map(|c| (c + 0.5).clamp(0.0, 255.0) as u32);
                r | (g << 8) | (b << 16) | (gs_alpha(level.alpha(i)) << 24)
            })
            .collect(),
        TexelFormat::Rgba5551 => picture
            .pixels
            .iter()
            .enumerate()
            .map(|(i, p)| {
                let alpha = u32::from(level.alpha(i) >= 128);
                five_bits(p[0]) | (five_bits(p[1]) << 5) | (five_bits(p[2]) << 10) | (alpha << 15)
            })
            .collect(),
    }
}

/// One `.etex`: `levels` from the pyramid's `first`.
fn write_etex(
    pyramid: &[Level],
    first: usize,
    levels: usize,
    format: TexelFormat,
    palette: &[[u8; 3]],
    flags: u16,
    fallback: AssetId,
) -> Vec<u8> {
    let units: Vec<LevelUnits> = pyramid[first..first + levels]
        .iter()
        .map(|level| LevelUnits {
            width: level.width,
            height: level.height,
            units: texel_units(level, format, palette),
        })
        .collect();
    let clut = match format {
        TexelFormat::Indexed8 | TexelFormat::Indexed4 => Some(palette),
        _ => None,
    };
    etex_from_units(&units, format, clut, flags, fallback)
}

/// A level's texels as the GS units its format stores, row by row.
struct LevelUnits {
    width: usize,
    height: usize,
    units: Vec<u32>,
}

/// An Indexed8 `.etex` of one level from its indices (`width` x `height`, powers of two from 8 to
/// 1024): with `palette`'s CLUT, or none (FLAG_NO_PALETTE) for an index map whose palette the
/// game makes, as a material's normals and a displacement's relief are.
pub fn indexed_etex(
    width: usize,
    height: usize,
    indices: &[u8],
    palette: Option<&[[u8; 3]]>,
) -> Result<Vec<u8>> {
    let side = |n: usize| n.is_power_of_two() && (MIN_SIZE..=MAX_SIZE).contains(&n);
    ensure!(
        side(width) && side(height) && indices.len() == width * height,
        "an index map is powers of two from {MIN_SIZE} to {MAX_SIZE} a side with an index a texel, \
         not {width}x{height} with {}",
        indices.len()
    );
    ensure!(
        palette.is_none_or(|p| p.len() <= CLUT_COLORS),
        "a CLUT holds {CLUT_COLORS} colours"
    );
    let level = LevelUnits {
        width,
        height,
        units: indices.iter().map(|&i| u32::from(i)).collect(),
    };
    let flags = if palette.is_none() {
        FLAG_NO_PALETTE
    } else {
        0
    };
    Ok(etex_from_units(
        &[level],
        TexelFormat::Indexed8,
        palette,
        flags,
        AssetId::default(),
    ))
}

/// The `.etex` of `levels` (level 0 first): their memory image, its rectangles, and `palette` as
/// the CLUT (indexed formats; None leaves it out).
fn etex_from_units(
    levels: &[LevelUnits],
    format: TexelFormat,
    palette: Option<&[[u8; 3]]>,
    flags: u16,
    fallback: AssetId,
) -> Vec<u8> {
    let psm = psm_of(format);
    let base = &levels[0];
    let layout = mip_layout(
        psm,
        base.width as u32,
        base.height as u32,
        levels.len() as u32,
    );

    let mut memory = GsMemory::new(layout.blocks);
    let mut level_table = [TextureLevel::default(); MAX_LEVELS];
    for (l, (slot, level)) in level_table.iter_mut().zip(levels).enumerate() {
        let (bp, bw) = (layout.tbp[l], layout.tbw[l]);
        for (i, &unit) in level.units.iter().enumerate() {
            let (x, y) = ((i % level.width) as u32, (i / level.width) as u32);
            assert!(
                memory.write(psm, bp, bw, x, y, unit),
                "every level lies in its layout's blocks"
            );
        }
        *slot = TextureLevel {
            block: bp,
            width: level.width as u16,
            height: level.height as u16,
            buffer_width: bw as u16,
            reserved: 0,
        };
    }

    // Each rectangle's words as PSMCT32 reads them at DBW 1; its block is its page's first.
    let mut rects = Vec::new();
    let mut upload: Vec<u8> = Vec::new();
    for rect in rectangles(layout.blocks) {
        let page_block = rect.y / 32 * 32;
        rects.push(TextureRect {
            block: page_block,
            x: rect.x as u16,
            y: (rect.y % 32) as u16,
            width: rect.width as u16,
            height: rect.height as u16,
            qword_offset: (upload.len() / 16) as u32,
        });
        for y in rect.y..rect.y + rect.height {
            for x in rect.x..rect.x + rect.width {
                let word = memory
                    .read(Psm::Ct32, 0, 1, x, y)
                    .expect("the rectangles cover the image");
                upload.extend_from_slice(&word.to_le_bytes());
            }
        }
    }

    // An indexed texture's CLUT as the renderer's palette slot holds it: all 256 words (Indexed4
    // reads the first 16 colours: CSM1's first 8 x 2 of the slot), the unused ones black.
    let clut: Vec<u32> = match palette {
        Some(palette) => {
            let mut colors = palette.to_vec();
            colors.resize(CLUT_COLORS, [0, 0, 0]);
            quantize::gs_clut(&colors)
        }
        None => Vec::new(),
    };
    let header_bytes = std::mem::size_of::<TextureHeader>();
    let palette_offset = header_bytes;
    let rect_offset = palette_offset + clut.len() * 4;
    let upload_offset =
        (rect_offset + rects.len() * std::mem::size_of::<TextureRect>()).next_multiple_of(16);

    let mut header = TextureHeader {
        file: FileHeader::default(),
        fallback,
        width: base.width as u16,
        height: base.height as u16,
        format,
        levels: levels.len() as u8,
        palette_colors: clut.len() as u16,
        blocks: layout.blocks,
        rect_count: rects.len() as u32,
        palette_offset: palette_offset as u32,
        rect_offset: rect_offset as u32,
        upload_offset: upload_offset as u32,
        upload_qwords: (upload.len() / 16) as u32,
        level: level_table,
        reserved: 0,
    };

    let mut out = Vec::with_capacity(upload_offset + upload.len());
    out.extend_from_slice(bytemuck::bytes_of(&header));
    for word in &clut {
        out.extend_from_slice(&word.to_le_bytes());
    }
    for rect in &rects {
        out.extend_from_slice(bytemuck::bytes_of(rect));
    }
    out.resize(upload_offset, 0);
    out.extend_from_slice(&upload);

    // The FileHeader covers what follows it: the rest of the header included.
    header.file = FileHeader::for_payload::<TextureHeader>(flags, &out[16..]);
    out[..16].copy_from_slice(bytemuck::bytes_of(&header.file));
    out
}

/// The image cooked under `options`; `fallback_id` names the fallback entry, if it gets one.
pub fn cook(image: &Rgba, options: &TextureOptions, fallback_id: AssetId) -> Result<CookedTexture> {
    let (width, height) = match options.size {
        Some(size) => {
            ensure!(
                size.is_power_of_two() && size <= MAX_SIZE,
                "a texture's size is a power of two up to {MAX_SIZE}, not {size}"
            );
            let height = (size as f64 * image.height as f64 / image.width as f64)
                .round()
                .max(1.0) as usize;
            (size, height.next_power_of_two().min(MAX_SIZE))
        }
        None => (image.width, image.height),
    };
    let side = |n: usize| n.is_power_of_two() && (MIN_SIZE..=MAX_SIZE).contains(&n);
    ensure!(
        side(width) && side(height),
        "a texture is powers of two from {MIN_SIZE} to {MAX_SIZE} on each side, not {width}x{height} \
         (give a size to resize it)"
    );

    let opaque = image.pixels.iter().all(|p| p[3] == 255);
    let pyramid = pyramid(image, width, height);
    let base = pyramid[0].picture();

    let (format, palette) = match options.format {
        FormatChoice::Rgba32 => (TexelFormat::Rgba32, Vec::new()),
        FormatChoice::Rgba5551 => (TexelFormat::Rgba5551, Vec::new()),
        FormatChoice::Indexed8 | FormatChoice::Indexed4 if !opaque => {
            bail!(
                "an indexed texture is opaque: this image has alpha (cook it as rgba32 or rgba5551)"
            )
        }
        FormatChoice::Indexed8 => (TexelFormat::Indexed8, palette_of(&base, 256)),
        FormatChoice::Indexed4 => (TexelFormat::Indexed4, palette_of(&base, 16)),
        FormatChoice::Auto if !opaque => (TexelFormat::Rgba32, Vec::new()),
        FormatChoice::Auto => {
            let sixteen = palette_of(&base, 16);
            if psnr(&base, &sixteen) >= INDEXED4_PSNR_DB {
                (TexelFormat::Indexed4, sixteen)
            } else {
                (TexelFormat::Indexed8, palette_of(&base, 256))
            }
        }
    };

    let levels = level_count(&pyramid, 0, options.mips);
    // A fallback's base is drawable too: both sides at least MIN_LEVEL (else there is none).
    let first_small = pyramid
        .iter()
        .position(|l| l.width <= FALLBACK_SIZE && l.height <= FALLBACK_SIZE)
        .expect("the pyramid ends at 1 x 1");
    let has_fallback = first_small > 0
        && pyramid[first_small].width >= MIN_LEVEL
        && pyramid[first_small].height >= MIN_LEVEL;

    let fallback = has_fallback.then(|| {
        let count = level_count(&pyramid, first_small, options.mips);
        write_etex(
            &pyramid,
            first_small,
            count,
            format,
            &palette,
            FLAG_IS_FALLBACK,
            AssetId::default(),
        )
    });
    let (flags, id) = if fallback.is_some() {
        (FLAG_HAS_FALLBACK, fallback_id)
    } else {
        (0, AssetId::default())
    };

    Ok(CookedTexture {
        format,
        levels,
        texture: write_etex(&pyramid, 0, levels, format, &palette, flags, id),
        fallback,
    })
}

/// An `.etex` read back (tests, `ember-cook list`): its header, palette and each level's texels as
/// GS units, the memory image rebuilt from the rectangles.
#[derive(Debug)]
pub struct ReadTexture {
    pub header: TextureHeader,
    /// The CLUT's colours in index order (R, G, B, A), CSM1 undone.
    pub palette: Vec<[u8; 4]>,
    pub levels: Vec<Vec<u32>>,
}

pub fn read(file: &[u8]) -> Result<ReadTexture> {
    let header_bytes = std::mem::size_of::<TextureHeader>();
    ensure!(
        file.len() >= header_bytes,
        "an .etex is {header_bytes} bytes at least"
    );
    let header: TextureHeader = *bytemuck::checked::try_from_bytes(&file[..header_bytes])
        .map_err(|e| anyhow::anyhow!("not an .etex header: {e}"))?;
    ensure!(&file[..4] == b"ETEX", "not an .etex (magic)");

    let section = |offset: u32, bytes: usize, what: &str| -> Result<&[u8]> {
        let start = offset as usize;
        file.get(start..start + bytes)
            .ok_or_else(|| anyhow::anyhow!("the {what} lies outside the file"))
    };
    let palette = section(
        header.palette_offset,
        usize::from(header.palette_colors) * 4,
        "palette",
    )?
    .as_chunks::<4>()
    .0
    .to_vec();
    let palette = (0..palette.len())
        .map(|i| palette[csm1(i as u32) as usize])
        .collect();
    let rect_bytes = section(
        header.rect_offset,
        header.rect_count as usize * 16,
        "rect table",
    )?;
    let upload = section(
        header.upload_offset,
        header.upload_qwords as usize * 16,
        "upload",
    )?;

    let mut memory = GsMemory::new(header.blocks);
    for chunk in rect_bytes.as_chunks::<16>().0 {
        let rect: TextureRect = bytemuck::pod_read_unaligned(chunk);
        let mut at = rect.qword_offset as usize * 16;
        for y in 0..u32::from(rect.height) {
            for x in 0..u32::from(rect.width) {
                let word = upload
                    .get(at..at + 4)
                    .ok_or_else(|| anyhow::anyhow!("a rectangle runs past the upload"))?;
                let value = u32::from_le_bytes([word[0], word[1], word[2], word[3]]);
                ensure!(
                    memory.write(
                        Psm::Ct32,
                        rect.block,
                        1,
                        u32::from(rect.x) + x,
                        u32::from(rect.y) + y,
                        value
                    ),
                    "a rectangle lies outside the image"
                );
                at += 4;
            }
        }
    }

    let psm = psm_of(header.format);
    let mut levels = Vec::new();
    for level in header.level.iter().take(usize::from(header.levels)) {
        let mut texels = Vec::with_capacity(usize::from(level.width) * usize::from(level.height));
        for y in 0..u32::from(level.height) {
            for x in 0..u32::from(level.width) {
                texels.push(
                    memory
                        .read(psm, level.block, u32::from(level.buffer_width), x, y)
                        .ok_or_else(|| anyhow::anyhow!("a level lies outside the image"))?,
                );
            }
        }
        levels.push(texels);
    }
    Ok(ReadTexture {
        header,
        palette,
        levels,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use ember_formats::hash::fnv1a32;

    /// A deterministic test card: coloured cells with a fine pattern, so levels differ.
    fn card(width: usize, height: usize, alpha: impl Fn(usize, usize) -> u8) -> Rgba {
        let mut pixels = Vec::with_capacity(width * height);
        for y in 0..height {
            for x in 0..width {
                let cell = (x / 8 + (y / 8) * 7) as u32;
                let fine = ((x ^ y) & 1) as u8 * 40;
                pixels.push([
                    (cell * 53 % 200) as u8 + fine,
                    (cell * 97 % 180) as u8 + fine,
                    (cell * 31 % 220) as u8,
                    alpha(x, y),
                ]);
            }
        }
        Rgba {
            width,
            height,
            pixels,
        }
    }

    fn opaque(_: usize, _: usize) -> u8 {
        255
    }

    #[test]
    fn levels_halve_to_eight_texels_and_round_trip() {
        let options = TextureOptions {
            format: FormatChoice::Indexed8,
            ..TextureOptions::default()
        };
        let cooked = cook(&card(128, 64, opaque), &options, AssetId { value: 7 }).unwrap();
        let read = read(&cooked.texture).unwrap();

        assert_eq!(read.header.levels, 4, "128x64 down to 16x8");
        assert_eq!(cooked.levels, 4);
        assert_eq!(read.header.palette_colors, 256);
        assert!(
            read.palette.iter().all(|c| c[3] == 0x80),
            "opaque CLUT alpha is 0x80"
        );
        let sizes: Vec<_> = read.header.level[..4]
            .iter()
            .map(|l| (l.width, l.height))
            .collect();
        assert_eq!(sizes, [(128, 64), (64, 32), (32, 16), (16, 8)]);
        assert_eq!(read.header.level[4], TextureLevel::default());

        // The levels written are the levels read: the indices of each level's picture.
        let pyramid = pyramid(&card(128, 64, opaque), 128, 64);
        let palette: Vec<[u8; 3]> = read.palette.iter().map(|c| [c[0], c[1], c[2]]).collect();
        for (l, texels) in read.levels.iter().enumerate() {
            let expected = texel_units(&pyramid[l], TexelFormat::Indexed8, &palette);
            assert_eq!(texels, &expected, "level {l}");
        }
        assert_ne!(read.levels[1][..16], read.levels[0][..16], "levels differ");
    }

    #[test]
    fn the_palette_is_the_gs_clut() {
        let options = TextureOptions {
            format: FormatChoice::Indexed8,
            ..TextureOptions::default()
        };
        let cooked = cook(&card(64, 64, opaque), &options, AssetId::default()).unwrap();
        let read = read(&cooked.texture).unwrap();
        let at = read.header.palette_offset as usize;
        let word = |slot: usize| {
            let bytes = &cooked.texture[at + slot * 4..at + slot * 4 + 4];
            [bytes[0], bytes[1], bytes[2], bytes[3]]
        };

        // Colours 0-7 stay; 8-15 sit in slots 16-23 and 16-23 in 8-15 (CSM1).
        assert_eq!(word(3), read.palette[3]);
        assert_eq!(word(16), read.palette[8]);
        assert_eq!(word(8), read.palette[16]);
        assert_eq!(word(255), read.palette[255]);
        assert_ne!(
            read.palette[8], read.palette[16],
            "the test needs them to differ"
        );
    }

    #[test]
    fn the_file_is_aligned_and_its_header_covers_the_rest() {
        let cooked = cook(
            &card(64, 64, opaque),
            &TextureOptions::default(),
            AssetId { value: 9 },
        )
        .unwrap();
        let read = read(&cooked.texture).unwrap();
        let header = read.header;

        assert_eq!(header.upload_offset % 16, 0);
        assert_eq!(
            cooked.texture.len(),
            header.upload_offset as usize + header.upload_qwords as usize * 16
        );
        assert_eq!(
            header.file.payload_bytes as usize,
            cooked.texture.len() - 16
        );
        assert_eq!(header.file.payload_hash, fnv1a32(&cooked.texture[16..]));
        assert_eq!(header.file.flags, FLAG_HAS_FALLBACK);
        assert_eq!(header.fallback, AssetId { value: 9 });

        // The rectangles hold every block once: as many words as the image has.
        assert_eq!(header.upload_qwords * 16, header.blocks * 256);
        let rect_blocks: u32 = cooked.texture[header.rect_offset as usize
            ..header.rect_offset as usize + header.rect_count as usize * 16]
            .as_chunks::<16>()
            .0
            .iter()
            .map(|c| {
                let rect: TextureRect = bytemuck::pod_read_unaligned(c);
                assert!(
                    rect.y < 32 && rect.block.is_multiple_of(32),
                    "page-relative: {rect:?}"
                );
                u32::from(rect.width) * u32::from(rect.height) / 64
            })
            .sum();
        assert_eq!(rect_blocks, header.blocks);
    }

    #[test]
    fn a_fallback_holds_the_small_levels() {
        let options = TextureOptions {
            format: FormatChoice::Indexed8,
            ..TextureOptions::default()
        };
        let cooked = cook(&card(128, 128, opaque), &options, AssetId { value: 3 }).unwrap();
        let main = read(&cooked.texture).unwrap();
        let fallback = read(cooked.fallback.as_ref().unwrap()).unwrap();

        assert_eq!(fallback.header.file.flags, FLAG_IS_FALLBACK);
        assert_eq!(fallback.header.fallback, AssetId::default());
        assert_eq!((fallback.header.width, fallback.header.height), (32, 32));
        assert_eq!(fallback.header.levels, 3, "32, 16, 8");
        assert_eq!(fallback.palette, main.palette);
        // Its levels are the main texture's from 32 x 32 on.
        assert_eq!(fallback.levels[0], main.levels[2]);
        assert_eq!(fallback.levels[2], main.levels[4]);

        // A texture of 32 x 32 or less has none.
        let small = cook(&card(32, 32, opaque), &options, AssetId { value: 3 }).unwrap();
        assert!(small.fallback.is_none());
        let header = read(&small.texture).unwrap().header;
        assert_eq!(
            (header.file.flags, header.fallback),
            (0, AssetId::default())
        );
    }

    #[test]
    fn formats_store_their_units() {
        let half = |x: usize, _: usize| if x < 32 { 255 } else { 0 };
        let image = card(64, 16, half);

        let direct = TextureOptions {
            format: FormatChoice::Rgba32,
            mips: false,
            size: None,
        };
        let read32 = read(&cook(&image, &direct, AssetId::default()).unwrap().texture).unwrap();
        assert_eq!(read32.header.palette_colors, 0);
        let first = image.pixels[0];
        assert_eq!(
            read32.levels[0][0],
            u32::from(first[0]) | u32::from(first[1]) << 8 | u32::from(first[2]) << 16 | 0x80 << 24
        );
        assert_eq!(read32.levels[0][40] >> 24, 0, "transparent alpha");

        let options5551 = TextureOptions {
            format: FormatChoice::Rgba5551,
            ..direct
        };
        let read16 = read(
            &cook(&image, &options5551, AssetId::default())
                .unwrap()
                .texture,
        )
        .unwrap();
        let unit = read16.levels[0][0];
        assert_eq!(unit & 0x1F, (u32::from(first[0]) * 31 + 127) / 255);
        assert_eq!(unit >> 15, 1);
        assert_eq!(read16.levels[0][40] >> 15, 0);

        let options4 = TextureOptions {
            format: FormatChoice::Indexed4,
            ..direct
        };
        let opaque_image = card(64, 16, opaque);
        let read4 = read(
            &cook(&opaque_image, &options4, AssetId::default())
                .unwrap()
                .texture,
        )
        .unwrap();
        assert_eq!(read4.header.palette_colors, 256, "a whole CLUT");
        assert!(read4.levels[0].iter().all(|&i| i < 16));
        assert!(
            read4.palette[16..].iter().all(|c| *c == [0, 0, 0, 0x80]),
            "black past 16"
        );

        assert!(
            cook(&image, &options4, AssetId::default()).is_err(),
            "indexed is opaque"
        );
    }

    #[test]
    fn auto_picks_by_alpha_and_error() {
        let auto = TextureOptions::default();
        let id = AssetId::default();

        let flat = Rgba {
            width: 16,
            height: 16,
            pixels: (0..256)
                .map(|i| {
                    if i % 3 == 0 {
                        [10, 20, 30, 255]
                    } else {
                        [200, 100, 50, 255]
                    }
                })
                .collect(),
        };
        assert_eq!(
            cook(&flat, &auto, id).unwrap().format,
            TexelFormat::Indexed4
        );

        let ramp = Rgba {
            width: 64,
            height: 8,
            pixels: (0..512)
                .map(|i| {
                    [
                        (i % 64 * 4) as u8,
                        (i % 64 * 2) as u8,
                        255 - (i % 64 * 4) as u8,
                        255,
                    ]
                })
                .collect(),
        };
        assert_eq!(
            cook(&ramp, &auto, id).unwrap().format,
            TexelFormat::Indexed8
        );

        let mut alpha = flat;
        alpha.pixels[5][3] = 0;
        assert_eq!(cook(&alpha, &auto, id).unwrap().format, TexelFormat::Rgba32);
    }

    #[test]
    fn sizes_are_checked_and_resized() {
        let id = AssetId::default();
        let options = TextureOptions::default();
        assert!(cook(&card(48, 32, opaque), &options, id).is_err());
        assert!(
            cook(&card(64, 4, opaque), &options, id).is_err(),
            "8 texels at least"
        );

        // A long, thin texture: its 32-wide level is 2 high, too small for a fallback.
        let thin = cook(&card(256, 16, opaque), &options, id).unwrap();
        assert!(thin.fallback.is_none());

        let resized = TextureOptions {
            size: Some(64),
            ..options
        };
        let header = read(&cook(&card(48, 24, opaque), &resized, id).unwrap().texture)
            .unwrap()
            .header;
        assert_eq!((header.width, header.height), (64, 32));
        assert!(
            cook(
                &card(48, 24, opaque),
                &TextureOptions {
                    size: Some(60),
                    ..options
                },
                id
            )
            .is_err()
        );
    }

    #[test]
    fn the_same_image_cooks_to_the_same_bytes() {
        let options = TextureOptions::default();
        let a = cook(&card(64, 32, opaque), &options, AssetId { value: 1 }).unwrap();
        let b = cook(&card(64, 32, opaque), &options, AssetId { value: 1 }).unwrap();
        assert_eq!(a.texture, b.texture);
        assert_eq!(a.fallback, b.fallback);
    }
}
