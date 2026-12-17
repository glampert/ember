// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: ember-tex, Ember's image baker (D-64): the boot splash (D-56) and materials (R4: a
//        k-means colour palette with PSMT8 indices, and 256 k-means normals with indices), each
//        written as C++ sources the build compiles in. M4's .etex cooking grows here.
// ================================================================================================

pub mod decode;
pub mod emit;
pub mod material;
pub mod normals;
pub mod quantize;
pub mod resample;
pub mod splash;
