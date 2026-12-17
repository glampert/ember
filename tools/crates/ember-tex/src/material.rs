// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: material.rs
// Brief: A material (R4, D-64): a colour map as a k-means palette of 256 colours and an index a
//        texel (no dither), and a NormalGL map as 256 k-means unit normals and an index a texel,
//        both square and a power of two, written as <stem>.material.cpp/.hpp holding a
//        renderer::MaterialImage (engine/renderer/material_image.hpp).
// ================================================================================================

use crate::decode::Rgba;
use crate::emit::{self, Sources};
use crate::{normals, quantize, resample};
use anyhow::{Result, ensure};
use std::fmt::Write as _;
use std::path::Path;

/// A palette's colours and normals (Indexed8: MaterialImage's formats).
pub const COLOURS: usize = 256;
pub const NORMALS: usize = 256;
/// k-means passes at most; both stop sooner once nothing moves.
pub const ITERATIONS: usize = 16;

/// A baked material: `size` x `size` indices into each palette.
pub struct Material {
    pub size: usize,
    pub palette: Vec<[u8; 3]>,
    pub color_indices: Vec<u8>,
    pub normals: Vec<[f64; 3]>,
    pub normal_indices: Vec<u8>,
}

/// The colour map and the normal map, each resized to `size` x `size` (a power of two) by area
/// averaging, the normals renormalized after.
pub fn bake(color: &Rgba, normal: &Rgba, size: usize) -> Result<Material> {
    ensure!(
        size.is_power_of_two(),
        "a material's size is a power of two, not {size}"
    );

    let picture = resample::resize(color, size, size);
    let seed = quantize::median_cut(&picture, COLOURS);
    let palette = quantize::kmeans(&picture, &seed, ITERATIONS);
    let color_indices = quantize::nearest_indices(&picture, &palette);

    let vectors = normals::decode_normals(normal);
    let resized = resample::resize_vectors(&vectors, normal.width, normal.height, size, size);
    let (normals, normal_indices) = normals::cluster(&resized, NORMALS, ITERATIONS);

    Ok(Material {
        size,
        palette,
        color_indices,
        normals,
        normal_indices,
    })
}

/// What the generated files name.
pub struct MaterialOut<'a> {
    /// The symbol is `ember::material::k<name>`.
    pub name: &'a str,
    /// The files are `<stem>.material.cpp` and `.hpp`.
    pub stem: &'a str,
    /// The sources' file names, for the banner.
    pub color_file: &'a str,
    pub normal_file: &'a str,
    pub material: &'a Material,
}

/// A float as C++ prints it back exactly: Rust's shortest round-trip form, with an `f`.
fn float_literal(value: f64) -> String {
    format!("{:?}f", value as f32)
}

/// The C++ declaration and definition: the index arrays aligned for DMA (64 bytes), the palette
/// in the GS scale (alpha 0x80) and in linear order (Renderer::create_palette reorders for CSM1).
pub fn sources(out: &MaterialOut) -> Sources {
    let MaterialOut {
        name,
        stem,
        color_file,
        normal_file,
        material,
    } = *out;
    let symbol = format!("k{name}");
    let inputs = format!("{color_file} and {normal_file}");
    let size = material.size;

    let mut header = emit::banner(&format!("{stem}.material.hpp"), &inputs);
    let _ = write!(
        header,
        "#pragma once\n\
         \n\
         #include \"ember/engine/renderer/material_image.hpp\"\n\
         \n\
         namespace ember::material\n\
         {{\n\
         extern const renderer::MaterialImage {symbol};\n\
         }} // namespace ember::material\n"
    );

    let mut palette = String::new();
    for [r, g, b] in &material.palette {
        let _ = writeln!(palette, "    {{ {r}, {g}, {b}, 0x80 }},");
    }
    let mut normals = String::new();
    for n in &material.normals {
        let _ = writeln!(
            normals,
            "    {{ {}, {}, {} }},",
            float_literal(n[0]),
            float_literal(n[1]),
            float_literal(n[2])
        );
    }

    let texels = size * size;
    let mut source = emit::banner(&format!("{stem}.material.cpp"), &inputs);
    let _ = write!(
        source,
        "// The sources' license is in their folder (ATTRIBUTION.md).\n\
         \n\
         #include \"material/{stem}.material.hpp\"\n\
         \n\
         namespace ember::material\n\
         {{\n\
         namespace\n\
         {{\n\
         \n\
         alignas(64) const u8 kColorIndices[{texels}] = {{\n\
         {}}};\n\
         \n\
         alignas(64) const u8 kNormalIndices[{texels}] = {{\n\
         {}}};\n\
         \n\
         const renderer::PaletteColor kColorPalette[{}] = {{\n\
         {palette}}};\n\
         \n\
         const Vec3 kNormals[{}] = {{\n\
         {normals}}};\n\
         \n\
         }} // namespace\n\
         \n\
         const renderer::MaterialImage {symbol} = {{\n    \
         \"{name}\",\n    \
         {size}, {size},\n    \
         renderer::TextureFormat::Indexed8, {{ kColorIndices, sizeof(kColorIndices) }}, kColorPalette,\n    \
         renderer::TextureFormat::Indexed8, {{ kNormalIndices, sizeof(kNormalIndices) }}, kNormals, {},\n\
         }};\n\
         \n\
         }} // namespace ember::material\n",
        emit::decimal_rows(&material.color_indices),
        emit::decimal_rows(&material.normal_indices),
        material.palette.len(),
        material.normals.len(),
        material.normals.len(),
    );

    Sources { header, source }
}

/// Writes `<stem>.material.hpp` and `.cpp` into `dir`.
pub fn write_sources(dir: &Path, out: &MaterialOut) -> Result<()> {
    emit::write_sources(dir, out.stem, "material", &sources(out))
}

/// `<stem>.color.png` (the quantized colour map) and `<stem>.normals.png` (each texel's palette
/// normal as RGB, NormalGL's encoding) into `dir`.
pub fn write_previews(dir: &Path, stem: &str, material: &Material) -> Result<()> {
    std::fs::create_dir_all(dir)?;
    let size = material.size;
    let colour: Vec<u8> = material
        .color_indices
        .iter()
        .flat_map(|&i| material.palette[usize::from(i)])
        .collect();
    emit::write_preview(&dir.join(format!("{stem}.color.png")), size, size, &colour)?;

    let normals: Vec<u8> = material
        .normal_indices
        .iter()
        .flat_map(|&i| {
            material.normals[usize::from(i)]
                .map(|c| ((c + 1.0) * 127.5 + 0.5).clamp(0.0, 255.0) as u8)
        })
        .collect();
    emit::write_preview(
        &dir.join(format!("{stem}.normals.png")),
        size,
        size,
        &normals,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    fn flat(size: usize, colour: [u8; 4]) -> Rgba {
        Rgba {
            width: size,
            height: size,
            pixels: vec![colour; size * size],
        }
    }

    #[test]
    fn a_flat_material_is_one_entry() {
        let material = bake(
            &flat(16, [10, 20, 30, 255]),
            &flat(16, [128, 128, 255, 255]),
            8,
        )
        .unwrap();
        assert_eq!(material.size, 8);
        assert_eq!(material.color_indices.len(), 64);
        let colour = material.palette[usize::from(material.color_indices[0])];
        assert_eq!(colour, [10, 20, 30]);
        assert!(
            material
                .color_indices
                .iter()
                .all(|&i| i == material.color_indices[0])
        );

        let normal = material.normals[usize::from(material.normal_indices[0])];
        assert!(normal[2] > 0.9999, "{normal:?}");
        assert!(
            material
                .normals
                .iter()
                .all(|n| (n[0] * n[0] + n[1] * n[1] + n[2] * n[2] - 1.0).abs() < 1e-9)
        );
        assert!(bake(&flat(16, [0; 4]), &flat(16, [0; 4]), 12).is_err());
    }

    #[test]
    fn the_generated_cpp_names_its_arrays_and_symbol() {
        let material = Material {
            size: 2,
            palette: vec![[1, 2, 3], [4, 5, 6]],
            color_indices: vec![0, 1, 1, 0],
            normals: vec![[0.0, 0.0, 1.0], [-0.6, 0.0, 0.8]],
            normal_indices: vec![1, 0, 0, 1],
        };
        let text = sources(&MaterialOut {
            name: "Bricks",
            stem: "bricks",
            color_file: "c.jpg",
            normal_file: "n.jpg",
            material: &material,
        });
        assert!(
            text.header
                .contains("extern const renderer::MaterialImage kBricks;\n")
        );
        assert!(
            text.source
                .contains("#include \"material/bricks.material.hpp\"\n")
        );
        assert!(
            text.source
                .contains("alignas(64) const u8 kColorIndices[4] = {\n0,1,1,0,\n};")
        );
        assert!(
            text.source
                .contains("alignas(64) const u8 kNormalIndices[4] = {\n1,0,0,1,\n};")
        );
        assert!(text.source.contains("    { 4, 5, 6, 0x80 },\n"));
        assert!(text.source.contains("    { -0.6f, 0.0f, 0.8f },\n"));
        assert!(text.source.contains("kNormals, 2,\n};"));
    }
}
