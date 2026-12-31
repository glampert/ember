// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: material.rs
// Brief: The `.emat` bump material (streaming.md §1, D-71): a colour map with its CLUT and a
//        normal-index map with the unit normals its indices name, which the game lights into a
//        palette every frame (D-65). Generated as engine/assets/formats/generated/material.hpp.
//
//   MaterialHeader (48 B)
//   normals       normal_count x 3 f32 (x, y, z; bit patterns, so both platforms read the same)
//   color         an .etex at color_offset (16-byte aligned): Indexed8, one level, its CLUT
//   normal        an .etex at normal_offset (16-byte aligned): Indexed8, one level, FLAG_NO_PALETTE
//
// Both maps are width x height, level 0 only: indices do not filter between levels. Each embedded
// .etex is a whole cooked file, FileHeader included, read in place.
// ================================================================================================

use crate::common::FileHeader;
use crate::layout::{Item, Module};
use bytemuck::{CheckedBitPattern, NoUninit};
use ember_formats_derive::CppLayout;

/// The start of a material file.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, NoUninit, CheckedBitPattern, CppLayout)]
#[cpp(format = "Material", magic = "EMAT", version = 1)]
pub struct MaterialHeader {
    pub file: FileHeader,
    /// Both maps' size, powers of two.
    pub width: u16,
    pub height: u16,
    /// Unit tangent-space normals (NormalGL: +x along u, +y up the image, +z out), at most 256.
    pub normal_count: u16,
    pub reserved: u16,
    /// From the start of the file, 4-byte aligned.
    pub normals_offset: u32,
    /// The colour map's .etex: offset (16-byte aligned) and size.
    pub color_offset: u32,
    pub color_bytes: u32,
    /// The normal-index map's .etex.
    pub normal_offset: u32,
    pub normal_bytes: u32,
    pub reserved2: u32,
}

pub fn module() -> Module {
    Module {
        name: "material",
        brief: &[
            "The .emat bump material (streaming.md §1, D-71): a colour map with its CLUT and a",
            "normal-index map with the unit normals its indices name.",
        ],
        uses: &["common"],
        constants: vec![],
        items: vec![Item::of_struct::<MaterialHeader>()],
    }
}
