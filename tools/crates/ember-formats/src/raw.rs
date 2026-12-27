// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: raw.rs
// Brief: The package entries no loader converts (streaming.md §1): bytes (`Blob`) and JSON text
//        (`Json`), each after a FileHeader whose payload they are. Generated as
//        engine/assets/formats/generated/raw.hpp.
// ================================================================================================

use crate::common::FileHeader;
use crate::layout::{Item, Module};
use bytemuck::{CheckedBitPattern, NoUninit};
use ember_formats_derive::CppLayout;

/// A blob: the header, then the bytes as they were.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, NoUninit, CheckedBitPattern, CppLayout)]
#[cpp(format = "Blob", magic = "EBLB", version = 1)]
pub struct BlobHeader {
    pub file: FileHeader,
}

/// A JSON document: the header, then its UTF-8 text (validated when cooked, no terminator).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, NoUninit, CheckedBitPattern, CppLayout)]
#[cpp(format = "Json", magic = "EJSN", version = 1)]
pub struct JsonHeader {
    pub file: FileHeader,
}

pub fn module() -> Module {
    Module {
        name: "raw",
        brief: &[
            "The package entries no loader converts (streaming.md §1): bytes (Blob) and JSON",
            "text (Json), each after a FileHeader whose payload they are.",
        ],
        uses: &["common"],
        constants: vec![],
        items: vec![
            Item::of_struct::<BlobHeader>(),
            Item::of_struct::<JsonHeader>(),
        ],
    }
}
