// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displacement.rs
// Brief: The `.edis` displacement map (streaming.md §1, D-71): a square surface's height-map
//        points at four levels of detail, which VU1's Displace moves out along the surface's
//        normal (D-66), and the relief they leave out as a normal-index map with its normals.
//        Generated as engine/assets/formats/generated/displacement.hpp.
//
//   DisplacementHeader (76 B)
//   levels        4 arrays of points (s16 height, gradient u, gradient v, 0: V4_16, 8 bytes each),
//                 each 16-byte aligned; level i has 1 << i quads a patch side, its patches whole
//                 qwords each (renderer/displacement_image.hpp), REF'd by the PS2 where they lie
//   relief normals  relief_normal_count x 3 f32 (bit patterns)
//   relief        an .etex at relief_offset (16-byte aligned): Indexed8, one level, FLAG_NO_PALETTE
// ================================================================================================

use crate::common::FileHeader;
use crate::layout::{Constant, Item, Module};
use bytemuck::{CheckedBitPattern, NoUninit};
use ember_formats_derive::CppLayout;

/// Levels of detail: 1, 2, 4 and 8 quads a patch side.
pub const LEVELS: usize = 4;

/// The start of a displacement file.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, NoUninit, CheckedBitPattern, CppLayout)]
#[cpp(format = "Displacement", magic = "EDIS", version = 1)]
pub struct DisplacementHeader {
    pub file: FileHeader,
    /// The relief map's width and height, a power of two.
    pub size: u16,
    /// Unit tangent-space normals the relief's indices name, at most 256.
    pub relief_normal_count: u16,
    /// A gradient lane's 1.0, in height per side length.
    pub gradient_scale: f32,
    /// The displacement at height 1 over the side the relief was made for.
    pub depth: f32,
    /// Each level's points: offset from the start of the file (16-byte aligned) and count.
    pub level_offset: [u32; LEVELS],
    pub level_points: [u32; LEVELS],
    /// 4-byte aligned.
    pub relief_normals_offset: u32,
    /// The relief's .etex: offset (16-byte aligned) and size.
    pub relief_offset: u32,
    pub relief_bytes: u32,
    pub reserved: u32,
}

pub fn module() -> Module {
    Module {
        name: "displacement",
        brief: &[
            "The .edis displacement map (streaming.md §1, D-71): a surface's height-map points at",
            "four levels of detail, and the relief they leave out.",
        ],
        uses: &["common"],
        constants: vec![Constant {
            name: "kDisplacementFileLevels",
            ty: "u32",
            value: LEVELS as u64,
            doc: &["Levels of detail: 1, 2, 4 and 8 quads a patch side."],
        }],
        items: vec![Item::of_struct::<DisplacementHeader>()],
    }
}
