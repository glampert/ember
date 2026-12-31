// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: ember-tex, Ember's image baker (D-64): the boot splash (D-56), written as C++ sources
//        the build compiles in; and the cooked files of packages: textures (.etex), materials
//        (R4: a k-means colour palette with PSMT8 indices, and 256 k-means normals with indices;
//        .emat) and displacement maps (R6, D-66: points at four levels of detail, and the relief
//        they leave out; .edis).
// ================================================================================================

pub mod cooked;
pub mod decode;
pub mod displacement;
pub mod emit;
pub mod material;
pub mod normals;
pub mod quantize;
pub mod resample;
pub mod splash;
pub mod texture;
