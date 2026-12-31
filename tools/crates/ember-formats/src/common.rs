// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: common.rs
// Brief: What every cooked format shares (streaming.md §1): the file header, asset IDs and asset
//        types. Generated as engine/assets/formats/generated/common.hpp.
// ================================================================================================

use crate::layout::{Item, Module};
use bytemuck::{CheckedBitPattern, NoUninit};
use ember_formats_derive::{CppEnum, CppLayout};

/// What a package entry holds, and which loader takes it.
#[repr(u8)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, NoUninit, CheckedBitPattern, CppEnum)]
pub enum AssetType {
    /// `.etex`: a GS memory image with its mips and CLUT.
    Texture = 0,
    /// `.emdl`: VIF-packed mesh batches.
    Model = 1,
    /// `.eanm`: quantized animation tracks.
    Animation = 2,
    /// `.ewld`: world sections, portals and spawns.
    World = 3,
    /// `.ecol`: a collision BVH.
    Collision = 4,
    /// `.esnd`: an SPU2 ADPCM sound bank.
    SoundBank = 5,
    /// `.estr`: an interleaved ADPCM stream.
    Stream = 6,
    /// `.emv`: MPEG-1 video with ADPCM audio.
    Video = 7,
    Font = 8,
    Json = 9,
    /// Bytes no loader interprets.
    Blob = 10,
    /// `.emat`: a bump material's colour and normal-index maps, and its normals.
    Material = 11,
    /// `.edis`: a displacement's points at four levels, and its relief.
    Displacement = 12,
}

/// An asset's name in packages: FNV-1a 64 of its normalized path (asset_id.rs).
#[repr(transparent)]
#[derive(
    Clone,
    Copy,
    Debug,
    Default,
    PartialEq,
    Eq,
    PartialOrd,
    Ord,
    Hash,
    NoUninit,
    CheckedBitPattern,
    CppLayout,
)]
pub struct AssetId {
    pub value: u64,
}

/// The first 16 bytes of every cooked file.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, NoUninit, CheckedBitPattern, CppLayout)]
pub struct FileHeader {
    /// The format's four characters, in file order (make_4cc).
    pub magic: u32,
    /// The format's version: the engine loads only the version it was built with.
    pub version: u16,
    /// Format-specific; 0 unless the format says otherwise.
    pub flags: u16,
    /// The bytes that follow this header and belong to it.
    pub payload_bytes: u32,
    /// FNV-1a 32 of those bytes.
    pub payload_hash: u32,
}

impl FileHeader {
    /// A header for `payload` in the format `T` names.
    pub fn for_payload<T: crate::layout::CppLayout>(flags: u16, payload: &[u8]) -> Self {
        let format = T::layout()
            .format
            .expect("FileHeader::for_payload takes a format's header type");
        Self {
            magic: u32::from_le_bytes(format.magic),
            version: format.version,
            flags,
            payload_bytes: u32::try_from(payload.len()).expect("a payload under 4 GiB"),
            payload_hash: crate::hash::fnv1a32(payload),
        }
    }
}

pub fn module() -> Module {
    Module {
        name: "common",
        brief: &[
            "What every cooked format shares (streaming.md §1): the file header, asset IDs and",
            "asset types.",
        ],
        uses: &[],
        constants: vec![],
        items: vec![
            Item::of_enum::<AssetType>(),
            Item::of_struct::<AssetId>(),
            Item::of_struct::<FileHeader>(),
        ],
    }
}
