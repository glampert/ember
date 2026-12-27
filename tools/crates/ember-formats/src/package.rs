// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: package.rs
// Brief: The `.epk` package (streaming.md §2): a header, a TOC sorted by AssetId, then the entries,
//        each starting on a 2048-byte sector in the order the game reads them. Generated as
//        engine/assets/formats/generated/package.hpp.
//
//   sector 0   PackageHeader (32 B), then entry_count PackageEntry (24 B each, sorted by id)
//   sector N   the entries, each sector aligned, raw or deflated; padding is zeros
//
// The header's FileHeader covers what follows it, as in every cooked file: the rest of the header
// and the TOC (payload_bytes is 16 + entry_count * 24). Each entry is itself a cooked file with a
// FileHeader of its own.
// ================================================================================================

use crate::common::{AssetId, AssetType, FileHeader};
use crate::layout::{Constant, Item, Module};
use bytemuck::{CheckedBitPattern, NoUninit};
use ember_formats_derive::{CppEnum, CppLayout};

/// A disc sector: entries start on one, so a package reads as long sequential runs.
pub const SECTOR_BYTES: u32 = 2048;

/// How a package entry is stored.
#[repr(u8)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, NoUninit, CheckedBitPattern, CppEnum)]
pub enum Compression {
    None = 0,
    /// miniz deflate (raw, no zlib header), inflated on the EE in 32 KiB steps.
    Deflate = 1,
}

/// The start of a package file.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, NoUninit, CheckedBitPattern, CppLayout)]
#[cpp(format = "Package", magic = "EPKG", version = 1)]
pub struct PackageHeader {
    /// Its payload is the rest of this header and the TOC.
    pub file: FileHeader,
    pub entry_count: u32,
    /// From the start of the file to the first PackageEntry.
    pub toc_offset: u32,
    /// The sector the first entry starts on.
    pub data_sector: u32,
    pub reserved: u32,
}

/// One asset in a package's TOC.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, NoUninit, CheckedBitPattern, CppLayout)]
pub struct PackageEntry {
    /// The TOC is sorted by this, for a binary search.
    pub id: AssetId,
    /// From the start of the file, in sectors.
    pub offset_sectors: u32,
    /// The bytes in the file (deflated or not).
    pub stored_bytes: u32,
    /// The bytes once inflated (stored_bytes when not compressed).
    pub bytes: u32,
    pub asset_type: AssetType,
    pub compression: Compression,
    pub reserved: u16,
}

pub fn module() -> Module {
    Module {
        name: "package",
        brief: &[
            "The .epk package (streaming.md §2): a header, a TOC sorted by AssetId, then the",
            "entries, each starting on a 2048-byte sector in the order the game reads them.",
        ],
        uses: &["common"],
        constants: vec![Constant {
            name: "kSectorBytes",
            ty: "u32",
            value: SECTOR_BYTES as u64,
            doc: &[
                "A disc sector: entries start on one, so a package reads as long sequential runs.",
            ],
        }],
        items: vec![
            Item::of_enum::<Compression>(),
            Item::of_struct::<PackageHeader>(),
            Item::of_struct::<PackageEntry>(),
        ],
    }
}
