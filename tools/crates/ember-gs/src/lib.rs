// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: ember-gs: the GS's local memory addressing (pages, blocks, columns) for the four storage
//        formats Ember cooks (PSMCT32, PSMCT16, PSMT8, PSMT4), so a texture can be laid out
//        exactly as the GS will hold it and stored as the words that recreate it (D-69). Also the
//        mip layout of a texture's levels in one run of blocks, the PSMCT32 rectangles that write
//        such a run at any block, and the CSM1 CLUT order.
//
// Ported from doom3-bfg-ps2 src/tools/assets/gs_memory.cpp and the layout half of gstx_v2.cpp (the
// author's own code, relicensed under D-1; docs/reuse.md). engine/assets/decode/gs_swizzle.cpp is
// the same model in C++; both are checked against what a GS stores (the PCSX2 unit test
// GsSwizzle.MatchesTheGs reads uploaded images back), and against each other by shared vectors.
// ================================================================================================

/// GS PSM codes, as TEX0 and BITBLTBUF write them.
#[repr(u8)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Psm {
    Ct32 = 0x00,
    Ct16 = 0x02,
    T8 = 0x13,
    T4 = 0x14,
}

pub const BLOCK_BYTES: usize = 256;
pub const PAGE_BLOCKS: u32 = 32;

// Address tables (GS manual 8.3): blocks within a page, then the pixel's unit within its block (a
// word for PSMCT32, a halfword for PSMCT16, a byte for PSMT8, a nibble for PSMT4). PSMT8 shares
// PSMCT32's block arrangement and PSMT4 shares PSMCT16's, which is what lets a 32-bit transfer
// write an 8- or 4-bit texture.

const BLOCKS_32: [[u8; 8]; 4] = [
    [0, 1, 4, 5, 16, 17, 20, 21],
    [2, 3, 6, 7, 18, 19, 22, 23],
    [8, 9, 12, 13, 24, 25, 28, 29],
    [10, 11, 14, 15, 26, 27, 30, 31],
];

const BLOCKS_16: [[u8; 4]; 8] = [
    [0, 2, 8, 10],
    [1, 3, 9, 11],
    [4, 6, 12, 14],
    [5, 7, 13, 15],
    [16, 18, 24, 26],
    [17, 19, 25, 27],
    [20, 22, 28, 30],
    [21, 23, 29, 31],
];

// The first column of each block; the others follow by the per-format rules in unit_in_block.
const COLUMN_32: [[u8; 8]; 2] = [[0, 1, 4, 5, 8, 9, 12, 13], [2, 3, 6, 7, 10, 11, 14, 15]];

const COLUMN_16: [[u8; 16]; 2] = [
    [0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27],
    [4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31],
];

// Rows 0-3 of a PSMT8 block (one 64-byte column); rows 4-7 are these XOR 96, rows 8-15 add 128.
const COLUMN_8: [[u8; 16]; 4] = [
    [0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54],
    [
        8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62,
    ],
    [33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23],
    [
        41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31,
    ],
];

// Rows 0-3 of a PSMT4 block, in nibbles; rows 4-7 are these XOR 192, rows 8-15 add 256.
const COLUMN_4: [[u16; 32]; 4] = [
    [
        0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106, 4, 12, 36, 44, 68, 76, 100,
        108, 6, 14, 38, 46, 70, 78, 102, 110,
    ],
    [
        16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122, 20, 28, 52, 60, 84, 92,
        116, 124, 22, 30, 54, 62, 86, 94, 118, 126,
    ],
    [
        65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43, 69, 77, 101, 109, 5, 13, 37,
        45, 71, 79, 103, 111, 7, 15, 39, 47,
    ],
    [
        81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59, 85, 93, 117, 125, 21,
        29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63,
    ],
];

impl Psm {
    pub const fn bits_per_pixel(self) -> u32 {
        match self {
            Psm::Ct32 => 32,
            Psm::Ct16 => 16,
            Psm::T8 => 8,
            Psm::T4 => 4,
        }
    }

    pub const fn page_width(self) -> u32 {
        match self {
            Psm::Ct32 | Psm::Ct16 => 64,
            Psm::T8 | Psm::T4 => 128,
        }
    }

    pub const fn page_height(self) -> u32 {
        match self {
            Psm::Ct32 => 32,
            Psm::Ct16 | Psm::T8 => 64,
            Psm::T4 => 128,
        }
    }

    pub const fn block_width(self) -> u32 {
        match self {
            Psm::Ct32 => 8,
            Psm::Ct16 | Psm::T8 => 16,
            Psm::T4 => 32,
        }
    }

    pub const fn block_height(self) -> u32 {
        match self {
            Psm::Ct32 | Psm::Ct16 => 8,
            Psm::T8 | Psm::T4 => 16,
        }
    }

    pub const fn is_indexed(self) -> bool {
        matches!(self, Psm::T8 | Psm::T4)
    }

    /// The units (pixels) of one 256-byte block.
    pub const fn units_per_block(self) -> u32 {
        BLOCK_BYTES as u32 * 8 / self.bits_per_pixel()
    }
}

/// The block holding pixel (x, y) of a buffer at block `bp` that is `bw` x 64 pixels wide.
pub fn block_number(psm: Psm, x: u32, y: u32, bp: u32, bw: u32) -> u32 {
    let pages_per_row = (bw * 64).div_ceil(psm.page_width()).max(1);
    let page = (y / psm.page_height()) * pages_per_row + x / psm.page_width();
    let block_x = ((x % psm.page_width()) / psm.block_width()) as usize;
    let block_y = ((y % psm.page_height()) / psm.block_height()) as usize;
    let block = match psm {
        Psm::Ct32 | Psm::T8 => BLOCKS_32[block_y][block_x],
        Psm::Ct16 | Psm::T4 => BLOCKS_16[block_y][block_x],
    };
    bp + page * PAGE_BLOCKS + u32::from(block)
}

/// The unit of pixel (x, y) within its block: a word, halfword, byte or nibble.
pub fn unit_in_block(psm: Psm, x: u32, y: u32) -> u32 {
    let (x, y) = (x as usize, y as usize);
    match psm {
        Psm::Ct32 => u32::from(COLUMN_32[y & 1][x & 7]) + 16 * ((y as u32 >> 1) & 3),
        Psm::Ct16 => u32::from(COLUMN_16[y & 1][x & 15]) + 32 * ((y as u32 >> 1) & 3),
        Psm::T8 => {
            let mut unit = u32::from(COLUMN_8[y & 3][x & 15]);
            if y & 4 != 0 {
                unit ^= 96;
            }
            unit + 128 * ((y as u32 >> 3) & 1)
        }
        Psm::T4 => {
            let mut unit = u32::from(COLUMN_4[y & 3][x & 31]);
            if y & 4 != 0 {
                unit ^= 192;
            }
            unit + 256 * ((y as u32 >> 3) & 1)
        }
    }
}

/// A run of blocks from block 0, read and written as the GS addresses them.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GsMemory {
    bytes: Vec<u8>,
}

impl GsMemory {
    pub fn new(blocks: u32) -> Self {
        Self {
            bytes: vec![0; blocks as usize * BLOCK_BYTES],
        }
    }

    pub fn from_bytes(bytes: Vec<u8>) -> Self {
        assert!(
            bytes.len().is_multiple_of(BLOCK_BYTES),
            "GS memory is whole blocks"
        );
        Self { bytes }
    }

    pub fn blocks(&self) -> u32 {
        (self.bytes.len() / BLOCK_BYTES) as u32
    }

    pub fn bytes(&self) -> &[u8] {
        &self.bytes
    }

    /// The pixel's unit index across the run, or None outside it.
    fn locate(&self, psm: Psm, bp: u32, bw: u32, x: u32, y: u32) -> Option<usize> {
        if bw == 0 {
            return None;
        }
        let block = block_number(psm, x, y, bp, bw);
        if block >= self.blocks() {
            return None;
        }
        Some(block as usize * psm.units_per_block() as usize + unit_in_block(psm, x, y) as usize)
    }

    /// False when the pixel's address lies outside the run.
    pub fn write(&mut self, psm: Psm, bp: u32, bw: u32, x: u32, y: u32, value: u32) -> bool {
        let Some(unit) = self.locate(psm, bp, bw, x, y) else {
            return false;
        };
        match psm {
            Psm::Ct32 => self.bytes[unit * 4..unit * 4 + 4].copy_from_slice(&value.to_le_bytes()),
            Psm::Ct16 => {
                self.bytes[unit * 2..unit * 2 + 2].copy_from_slice(&(value as u16).to_le_bytes())
            }
            Psm::T8 => self.bytes[unit] = value as u8,
            Psm::T4 => {
                let byte = &mut self.bytes[unit / 2];
                let nibble = (value & 0x0F) as u8;
                *byte = if unit & 1 != 0 {
                    (*byte & 0x0F) | (nibble << 4)
                } else {
                    (*byte & 0xF0) | nibble
                };
            }
        }
        true
    }

    pub fn read(&self, psm: Psm, bp: u32, bw: u32, x: u32, y: u32) -> Option<u32> {
        let unit = self.locate(psm, bp, bw, x, y)?;
        let b = &self.bytes;
        Some(match psm {
            Psm::Ct32 => u32::from_le_bytes([
                b[unit * 4],
                b[unit * 4 + 1],
                b[unit * 4 + 2],
                b[unit * 4 + 3],
            ]),
            Psm::Ct16 => u32::from(u16::from_le_bytes([b[unit * 2], b[unit * 2 + 1]])),
            Psm::T8 => u32::from(b[unit]),
            Psm::T4 => {
                if unit & 1 != 0 {
                    u32::from(b[unit / 2] >> 4)
                } else {
                    u32::from(b[unit / 2] & 0x0F)
                }
            }
        })
    }
}

/// TBW for a level of this width: the smallest covering it, at least 1, and even (at least 2) for
/// PSMT8 and PSMT4 (gs-renderer.md: their stride is 128 pixels).
pub fn buffer_width(psm: Psm, width: u32) -> u32 {
    let units = width.div_ceil(64);
    if psm.is_indexed() {
        ((units + 1) & !1).max(2)
    } else {
        units.max(1)
    }
}

/// A level's extent: the base's halved `level` times, at least 1.
pub fn level_extent(extent: u32, level: u32) -> u32 {
    (extent >> level).max(1)
}

/// The blocks a width x height region of the format takes at block 0 with buffer width `bw`,
/// sorted and unique.
pub fn footprint(psm: Psm, width: u32, height: u32, bw: u32) -> Vec<u32> {
    let step_x = width.min(psm.block_width());
    let step_y = height.min(psm.block_height());
    let mut blocks = Vec::new();
    let mut y = 0;
    while y < height {
        let mut x = 0;
        while x < width {
            blocks.push(block_number(psm, x, y, 0, bw));
            x += step_x;
        }
        y += step_y;
    }
    // The far corner too: a step can stop short of the last block row or column.
    blocks.push(block_number(psm, width - 1, height - 1, 0, bw));
    blocks.sort_unstable();
    blocks.dedup();
    blocks
}

/// Where each level of a mipmapped texture lies in one run of blocks from block 0.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct MipLayout {
    /// Each level's base block (TBP0, then TBP1-6).
    pub tbp: Vec<u32>,
    /// Each level's buffer width (TBW0, then TBW1-6).
    pub tbw: Vec<u32>,
    /// The run's length: the highest block used, plus one.
    pub blocks: u32,
}

/// The lowest base where every block of `footprint` is free; marks them used.
fn place(footprint: &[u32], used: &mut Vec<bool>) -> u32 {
    let mut base = 0u32;
    loop {
        let free = footprint
            .iter()
            .all(|&block| used.get((base + block) as usize).is_none_or(|taken| !taken));
        if free {
            for &block in footprint {
                let at = (base + block) as usize;
                if at >= used.len() {
                    used.resize(at + 1, false);
                }
                used[at] = true;
            }
            return base;
        }
        base += 1;
    }
}

/// The levels of a `width` x `height` texture placed first-fit in one run (GSTX v2's layout): a
/// small level can sit in blocks a larger one leaves free in its pages.
pub fn mip_layout(psm: Psm, width: u32, height: u32, levels: u32) -> MipLayout {
    assert!((1..=7).contains(&levels), "the GS has 1 to 7 levels");
    let mut used = Vec::new();
    let mut layout = MipLayout {
        tbp: Vec::new(),
        tbw: Vec::new(),
        blocks: 0,
    };
    for level in 0..levels {
        let w = level_extent(width, level);
        let h = level_extent(height, level);
        let bw = buffer_width(psm, w);
        layout.tbw.push(bw);
        layout.tbp.push(place(&footprint(psm, w, h, bw), &mut used));
    }
    layout.blocks = used.len() as u32;
    layout
}

/// A rectangle of a 64-wide PSMCT32 buffer, in pixels.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Rect {
    pub x: u32,
    pub y: u32,
    pub width: u32,
    pub height: u32,
}

/// The rectangles of a 64-wide PSMCT32 buffer that cover blocks `[0, blocks)` in block order:
/// whole pages first (at most 32 a rectangle: TRXPOS has 11 bits of y), then one rectangle per set
/// bit of `blocks % 32`. Inside a page the blocks run in Morton order (x0 y0 x1 y1 x2), so each
/// power-of-two run of blocks is one rectangle. Uploaded at DBP = any block with DBW 1, they write
/// the run there unchanged.
pub fn rectangles(blocks: u32) -> Vec<Rect> {
    let mut out = Vec::new();
    let mut position = 0u32;
    while blocks - position >= PAGE_BLOCKS {
        let pages = ((blocks - position) / PAGE_BLOCKS).min(32);
        out.push(Rect {
            x: 0,
            y: position / PAGE_BLOCKS * 32,
            width: 64,
            height: pages * 32,
        });
        position += pages * PAGE_BLOCKS;
    }

    // (blocks in the run, width, height)
    const SIZES: [(u32, u32, u32); 5] = [
        (16, 32, 32),
        (8, 32, 16),
        (4, 16, 16),
        (2, 16, 8),
        (1, 8, 8),
    ];
    for (run, width, height) in SIZES {
        if (blocks - position) & run == 0 {
            continue;
        }
        let block = position % PAGE_BLOCKS;
        let x = ((block & 1) | (((block >> 2) & 1) << 1) | (((block >> 4) & 1) << 2)) * 8;
        let y = position / PAGE_BLOCKS * 32 + (((block >> 1) & 1) | (((block >> 3) & 1) << 1)) * 8;
        out.push(Rect {
            x,
            y,
            width,
            height,
        });
        position += run;
    }
    out
}

/// A CLUT index in CSM1 order: the two middle 8-entry blocks of every 32 swap. Its own inverse.
pub const fn csm1(index: u32) -> u32 {
    (index & !0x18) | ((index & 0x08) << 1) | ((index & 0x10) >> 1)
}

#[cfg(test)]
mod tests {
    use super::*;

    const ALL: [Psm; 4] = [Psm::Ct32, Psm::Ct16, Psm::T8, Psm::T4];

    fn fnv1a32(bytes: &[u8]) -> u32 {
        bytes.iter().fold(0x811c_9dc5u32, |h, &b| {
            (h ^ u32::from(b)).wrapping_mul(16_777_619)
        })
    }

    /// Every unit of a page is reached exactly once by the page's pixels.
    #[test]
    fn a_page_maps_its_pixels_one_to_one() {
        for psm in ALL {
            let bw = psm.page_width() / 64;
            let mut seen = vec![false; PAGE_BLOCKS as usize * psm.units_per_block() as usize];
            for y in 0..psm.page_height() {
                for x in 0..psm.page_width() {
                    let block = block_number(psm, x, y, 0, bw);
                    assert!(block < PAGE_BLOCKS, "{psm:?} ({x}, {y})");
                    let unit = (block * psm.units_per_block() + unit_in_block(psm, x, y)) as usize;
                    assert!(!seen[unit], "{psm:?}: unit {unit} twice, at ({x}, {y})");
                    seen[unit] = true;
                }
            }
            assert!(seen.iter().all(|&s| s), "{psm:?}: a unit no pixel reaches");
        }
    }

    #[test]
    fn writes_and_reads_back_every_format() {
        for psm in ALL {
            let mut memory = GsMemory::new(256);
            let mask = if psm.bits_per_pixel() == 32 {
                u32::MAX
            } else {
                (1 << psm.bits_per_pixel()) - 1
            };
            let value = |x: u32, y: u32| (x * 31 + y * 17 + 5).wrapping_mul(2_654_435_761) & mask;
            for y in 0..40 {
                for x in 0..40 {
                    assert!(memory.write(psm, 3, 2, x, y, value(x, y)));
                }
            }
            for y in 0..40 {
                for x in 0..40 {
                    assert_eq!(
                        memory.read(psm, 3, 2, x, y),
                        Some(value(x, y)),
                        "{psm:?} ({x}, {y})"
                    );
                }
            }
            assert!(!memory.write(psm, 0, 1, 0, 100_000, 1), "outside the run");
        }
    }

    /// PSMT8 shares PSMCT32's block order and PSMT4 PSMCT16's (what lets a 32-bit image write them).
    #[test]
    fn indexed_formats_share_the_direct_block_orders() {
        for (indexed, direct) in [(Psm::T8, Psm::Ct32), (Psm::T4, Psm::Ct16)] {
            for by in 0..4 {
                for bx in 0..8 {
                    let x = bx * indexed.block_width();
                    let y = by * indexed.block_height();
                    let i = block_number(indexed, x, y, 0, 2);
                    let d = block_number(
                        direct,
                        bx * direct.block_width(),
                        by * direct.block_height(),
                        0,
                        1,
                    );
                    if bx < indexed.page_width() / indexed.block_width()
                        && by < indexed.page_height() / indexed.block_height()
                    {
                        assert_eq!(i, d, "{indexed:?} block ({bx}, {by})");
                    }
                }
            }
        }
    }

    #[test]
    fn buffer_widths() {
        assert_eq!(buffer_width(Psm::T8, 8), 2);
        assert_eq!(buffer_width(Psm::T8, 128), 2);
        assert_eq!(buffer_width(Psm::T8, 192), 4);
        assert_eq!(buffer_width(Psm::T4, 512), 8);
        assert_eq!(buffer_width(Psm::Ct32, 8), 1);
        assert_eq!(buffer_width(Psm::Ct16, 640), 10);
    }

    #[test]
    fn a_single_level_takes_its_far_corner_blocks() {
        // A whole PSMT8 page, and a quarter of one (64 x 32 touches the first 8 x 2... blocks).
        assert_eq!(mip_layout(Psm::T8, 128, 64, 1).blocks, 32);
        assert_eq!(mip_layout(Psm::Ct32, 64, 32, 1).blocks, 32);
        assert_eq!(mip_layout(Psm::T8, 16, 16, 1).blocks, 1);
        assert_eq!(mip_layout(Psm::T4, 32, 16, 1).blocks, 1);
    }

    #[test]
    fn small_levels_fill_what_larger_ones_leave() {
        // 256 x 256 PSMT8 is 8 pages; its 128 x 128 level is 2 more; the levels below 64 wide sit in
        // blocks of the 128 x 128's pages... or after; either way the run stays under 11 pages.
        let layout = mip_layout(Psm::T8, 256, 256, 6);
        assert_eq!(layout.tbp[0], 0);
        assert_eq!(layout.tbw, [4, 2, 2, 2, 2, 2]);
        assert!(layout.blocks <= 11 * PAGE_BLOCKS, "{layout:?}");

        // Levels never overlap.
        let mut owner = vec![None; layout.blocks as usize];
        for level in 0..6 {
            let w = level_extent(256, level);
            for block in footprint(Psm::T8, w, w, layout.tbw[level as usize]) {
                let at = (layout.tbp[level as usize] + block) as usize;
                assert!(
                    owner[at].is_none(),
                    "level {level} overlaps level {:?}",
                    owner[at]
                );
                owner[at] = Some(level);
            }
        }
    }

    #[test]
    fn rectangles_cover_the_run_once_in_order() {
        for blocks in [1, 2, 5, 31, 32, 33, 63, 100, 1024 + 7, 2048] {
            let mut covered = vec![0u8; blocks as usize];
            for rect in rectangles(blocks) {
                assert!(rect.width.is_multiple_of(8) && rect.height.is_multiple_of(8));
                for y in (rect.y..rect.y + rect.height).step_by(8) {
                    for x in (rect.x..rect.x + rect.width).step_by(8) {
                        let block = block_number(Psm::Ct32, x, y, 0, 1) as usize;
                        assert!(
                            block < blocks as usize,
                            "{blocks}: block {block} past the run"
                        );
                        covered[block] += 1;
                    }
                }
            }
            assert!(covered.iter().all(|&c| c == 1), "{blocks}: {covered:?}");
            assert!(rectangles(blocks).len() <= 7 || blocks > 1024);
        }
    }

    #[test]
    fn csm1_swaps_the_middle_blocks() {
        assert_eq!(csm1(0), 0);
        assert_eq!(csm1(8), 16);
        assert_eq!(csm1(16), 8);
        assert_eq!(csm1(24), 24);
        assert_eq!(csm1(40), 48);
        for i in 0..256 {
            assert_eq!(csm1(csm1(i)), i);
        }
    }

    /// Shared with engine/tests/unit/assets/gs_swizzle_tests.cpp (kSwizzleVectors): each format's
    /// one-page image of `value(x, y)`, its bytes' FNV-1a 32. The C++ decoder must agree.
    pub(crate) fn vector_value(psm: Psm, x: u32, y: u32) -> u32 {
        let v = x.wrapping_mul(7) ^ y.wrapping_mul(13) ^ (x * y);
        match psm {
            Psm::Ct32 => v.wrapping_mul(0x0101_0101) ^ 0x8040_2010,
            Psm::Ct16 => v.wrapping_mul(0x0101) & 0xFFFF,
            Psm::T8 => v & 0xFF,
            Psm::T4 => v & 0x0F,
        }
    }

    #[test]
    fn the_shared_vectors() {
        let expected: [(Psm, u32); 4] = [
            (Psm::Ct32, 0x8d06_bff1),
            (Psm::Ct16, 0xa47b_2c68),
            (Psm::T8, 0x1e07_f1c5),
            (Psm::T4, 0xe176_a1c5),
        ];
        let mut wrong = Vec::new();
        for (psm, hash) in expected {
            let mut memory = GsMemory::new(PAGE_BLOCKS);
            let bw = psm.page_width() / 64;
            for y in 0..psm.page_height() {
                for x in 0..psm.page_width() {
                    memory.write(psm, 0, bw, x, y, vector_value(psm, x, y));
                }
            }
            let found = fnv1a32(memory.bytes());
            if found != hash {
                wrong.push(format!("{psm:?}: {found:#010x}"));
            }
        }
        assert!(wrong.is_empty(), "the vectors changed: {wrong:?}");
    }
}
