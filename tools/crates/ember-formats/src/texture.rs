// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture.rs
// Brief: The `.etex` texture (streaming.md §1, D-69): a texture's GS memory image with its mips,
//        ready to upload as PSMCT32 rectangles at any block, and its palette. Generated as
//        engine/assets/formats/generated/texture.hpp.
//
//   TextureHeader (144 B)
//   palette       palette_colors PSMCT32 words: the CLUT as the GS reads it (R, G, B, A in bytes,
//                 GS alpha 0x80 = 1.0) in CSM1 order, 256 of them for both indexed formats
//   rects         rect_count x TextureRect (16 B each)
//   upload        at upload_offset (16-byte aligned): each rect's PSMCT32 words, row by row
//
// The memory image is `blocks` 256-byte blocks from block 0, the levels placed in it first-fit
// (ember-gs mip_layout). The rects cover it in block order; one written with BITBLTBUF DBP =
// placement + rect.block, DBW 1, PSMCT32, at (x, y) puts its blocks there unchanged, so the
// texture relocates to any block by one add (TBP0 and every MIPTBP level). The CLUT is not in the
// image: Ember's palettes are renderer objects (D-60), each a 256-word slot the CLUT is copied
// into as it is (Indexed4 reads its first 16 colours: CSM1's first 8 x 2 of the slot).
//
// A texture larger than 32 x 32 has a fallback (flags HasFallback): its levels of 32 x 32 and
// below as an `.etex` of their own (flags IsFallback), packed next to it as `<path>#fallback`.
// ================================================================================================

use crate::common::{AssetId, FileHeader};
use crate::layout::{Constant, Item, Module};
use bytemuck::{CheckedBitPattern, NoUninit, Pod, Zeroable};
use ember_formats_derive::{CppEnum, CppLayout};

/// The GS has seven levels at most: TEX1.MXL is 0 to 6.
pub const MAX_LEVELS: usize = 7;

/// FileHeader flags: the texture has a fallback entry.
pub const FLAG_HAS_FALLBACK: u16 = 1;
/// FileHeader flags: this is a fallback entry.
pub const FLAG_IS_FALLBACK: u16 = 2;
/// FileHeader flags: an indexed texture without a CLUT, whose palette the game makes (a normal-index
/// map, lit into a palette every frame).
pub const FLAG_NO_PALETTE: u16 = 4;

/// How a texture's texels are stored: renderer::TextureFormat, value for value.
#[repr(u8)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, NoUninit, CheckedBitPattern, CppEnum)]
pub enum TexelFormat {
    /// PSMCT32: R, G, B, A (GS alpha).
    Rgba32 = 0,
    /// PSMT8: a byte a texel into 256 palette colours.
    Indexed8 = 1,
    /// PSMT4: a nibble a texel into the palette's first 16 colours.
    Indexed4 = 2,
    /// PSMCT16: 5 bits a channel and an alpha bit.
    Rgba5551 = 3,
}

/// A level: where it lies in the memory image.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Pod, Zeroable, CppLayout)]
pub struct TextureLevel {
    /// Its base block in the image (TBP, before the placement is added).
    pub block: u32,
    pub width: u16,
    pub height: u16,
    /// TBW, in 64 texels (even for the indexed formats).
    pub buffer_width: u16,
    pub reserved: u16,
}

/// A PSMCT32 rectangle of the upload, in a 64-wide buffer starting at `block`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Pod, Zeroable, CppLayout)]
pub struct TextureRect {
    /// Its buffer's base block in the image (a page's first block).
    pub block: u32,
    pub x: u16,
    pub y: u16,
    pub width: u16,
    pub height: u16,
    /// Where its words start in the upload, in qwords (width * height / 4 of them).
    pub qword_offset: u32,
}

/// The start of a texture file.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, NoUninit, CheckedBitPattern, CppLayout)]
#[cpp(format = "Texture", magic = "ETEX", version = 3)]
pub struct TextureHeader {
    /// flags: has a fallback, is one, has no palette (FLAG_HAS_FALLBACK, FLAG_IS_FALLBACK,
    /// FLAG_NO_PALETTE).
    pub file: FileHeader,
    /// The fallback entry's id when FLAG_HAS_FALLBACK is set, else 0.
    pub fallback: AssetId,
    /// Level 0's size, powers of two.
    pub width: u16,
    pub height: u16,
    pub format: TexelFormat,
    /// 1 to 7.
    pub levels: u8,
    /// 0 for the direct formats (and FLAG_NO_PALETTE), 256 for the indexed ones.
    pub palette_colors: u16,
    /// The memory image's length in blocks.
    pub blocks: u32,
    pub rect_count: u32,
    /// From the start of the file.
    pub palette_offset: u32,
    pub rect_offset: u32,
    /// 16-byte aligned.
    pub upload_offset: u32,
    pub upload_qwords: u32,
    /// The first `levels` are used; the rest are zeros.
    pub level: [TextureLevel; MAX_LEVELS],
    pub reserved: u32,
}

pub fn module() -> Module {
    Module {
        name: "texture",
        brief: &[
            "The .etex texture (streaming.md §1, D-69): a texture's GS memory image with its mips,",
            "ready to upload as PSMCT32 rectangles at any block, and its palette.",
        ],
        uses: &["common"],
        constants: vec![
            Constant {
                name: "kTextureMaxLevels",
                ty: "u32",
                value: MAX_LEVELS as u64,
                doc: &["The GS has seven levels at most: TEX1.MXL is 0 to 6."],
            },
            Constant {
                name: "kTextureHasFallback",
                ty: "u16",
                value: u64::from(FLAG_HAS_FALLBACK),
                doc: &["FileHeader flags: the texture has a fallback entry."],
            },
            Constant {
                name: "kTextureIsFallback",
                ty: "u16",
                value: u64::from(FLAG_IS_FALLBACK),
                doc: &["FileHeader flags: this is a fallback entry."],
            },
            Constant {
                name: "kTextureNoPalette",
                ty: "u16",
                value: u64::from(FLAG_NO_PALETTE),
                doc: &[
                    "FileHeader flags: an indexed texture without a CLUT, whose palette the game",
                    "makes (a normal-index map, lit into a palette every frame).",
                ],
            },
        ],
        items: vec![
            Item::of_enum::<TexelFormat>(),
            Item::of_struct::<TextureLevel>(),
            Item::of_struct::<TextureRect>(),
            Item::of_struct::<TextureHeader>(),
        ],
    }
}
