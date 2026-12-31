// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: ember-formats (D-67): the cooked formats' binary layouts, defined once as #[repr(C)]
//        structs and generated into the engine's C++ headers (engine/assets/formats/generated/)
//        by `ember-cook codegen`, with their magics, versions and layout hashes. Also the hashes
//        the formats use and AssetIds.
//
// Layouts derive bytemuck's NoUninit (written with bytes_of: no padding, every byte defined) and
// CheckedBitPattern (read with checked::try_from_bytes: an enum field out of range is an error,
// not undefined), plus CppLayout or CppEnum for the generator. An array field's element type must
// be Pod (bytemuck implements its traits for arrays of Pod only), so a struct used in an array
// derives Pod and Zeroable and has no enum fields.
// ================================================================================================

// The derives name `::ember_formats::...`, which this crate must answer to itself as well.
extern crate self as ember_formats;

pub mod asset_id;
pub mod codegen;
pub mod common;
pub mod displacement;
pub mod hash;
pub mod layout;
pub mod material;
pub mod package;
pub mod raw;
pub mod texture;

pub use ember_formats_derive::{CppEnum, CppLayout};
