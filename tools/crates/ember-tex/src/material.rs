// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: material.rs
// Brief: A material (R4, D-64): a colour map as a k-means palette of 256 colours and an index a
//        texel (no dither), and a NormalGL map as 256 k-means unit normals and an index a texel,
//        both square and a power of two, cooked into an `.emat` (ember-formats material.rs) that
//        the engine loads as a renderer::MaterialAsset.
// ================================================================================================

use crate::decode::Rgba;
use crate::{cooked, emit, normals, quantize, resample, texture};
use anyhow::{Result, ensure};
use ember_formats::common::FileHeader;
use ember_formats::material::MaterialHeader;
use std::path::Path;

/// A palette's colours and normals (Indexed8).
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

/// The material as an `.emat` (ember-formats material.rs): its normals, then the colour map's
/// `.etex` (its CLUT from the palette) and the normal-index map's (no palette: the game lights one
/// every frame), level 0 each.
pub fn cook(material: &Material) -> Result<Vec<u8>> {
    let size = material.size;
    let color =
        texture::indexed_etex(size, size, &material.color_indices, Some(&material.palette))?;
    let normal = texture::indexed_etex(size, size, &material.normal_indices, None)?;
    ensure!(
        material.normals.len() <= NORMALS,
        "a material has {NORMALS} normals at most"
    );

    let mut out = vec![0u8; std::mem::size_of::<MaterialHeader>()];
    let normals_offset = out.len();
    cooked::put_normals(&mut out, &material.normals);
    let color_offset = cooked::put_aligned(&mut out, &color);
    let normal_offset = cooked::put_aligned(&mut out, &normal);

    let mut header = MaterialHeader {
        file: FileHeader::default(),
        width: size as u16,
        height: size as u16,
        normal_count: material.normals.len() as u16,
        reserved: 0,
        normals_offset: normals_offset as u32,
        color_offset: color_offset as u32,
        color_bytes: color.len() as u32,
        normal_offset: normal_offset as u32,
        normal_bytes: normal.len() as u32,
        reserved2: 0,
    };
    cooked::finish(&mut out, &mut header, |h| &mut h.file, 0);
    Ok(out)
}

/// An `.emat` read back (tests): its header, normals and both maps.
pub struct ReadMaterial {
    pub header: MaterialHeader,
    pub normals: Vec<[f32; 3]>,
    pub color: texture::ReadTexture,
    pub normal: texture::ReadTexture,
}

pub fn read(file: &[u8]) -> Result<ReadMaterial> {
    let header: MaterialHeader = cooked::header(file, b"EMAT")?;
    Ok(ReadMaterial {
        header,
        normals: cooked::normals(
            file,
            header.normals_offset,
            usize::from(header.normal_count),
        )?,
        color: texture::read(cooked::section(
            file,
            header.color_offset,
            header.color_bytes as usize,
            "colour map",
        )?)?,
        normal: texture::read(cooked::section(
            file,
            header.normal_offset,
            header.normal_bytes as usize,
            "normal map",
        )?)?,
    })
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
    fn the_emat_holds_the_baked_material() {
        let material = Material {
            size: 8,
            palette: vec![[1, 2, 3], [4, 5, 6]],
            color_indices: (0..64).map(|i| (i % 2) as u8).collect(),
            normals: vec![[0.0, 0.0, 1.0], [-0.6, 0.0, 0.8]],
            normal_indices: (0..64).map(|i| ((i / 8) % 2) as u8).collect(),
        };
        let file = cook(&material).unwrap();
        let read = read(&file).unwrap();

        assert_eq!((read.header.width, read.header.height), (8, 8));
        assert_eq!(read.normals, vec![[0.0, 0.0, 1.0], [-0.6f32, 0.0, 0.8f32]]);
        assert_eq!(read.header.normals_offset % 4, 0);
        assert_eq!(read.header.color_offset % 16, 0);
        assert_eq!(read.header.normal_offset % 16, 0);
        assert_eq!(read.header.file.payload_bytes as usize, file.len() - 16);
        assert_eq!(
            read.header.file.payload_hash,
            ember_formats::hash::fnv1a32(&file[16..])
        );

        // The colour map with its CLUT, the normal map without one, level 0 each.
        let index = |units: &[u32]| units.iter().map(|&u| u as u8).collect::<Vec<_>>();
        assert_eq!(read.color.header.levels, 1);
        assert_eq!(index(&read.color.levels[0]), material.color_indices);
        assert_eq!(read.color.palette[1], [4, 5, 6, 0x80]);
        assert_eq!(read.normal.header.palette_colors, 0);
        assert_eq!(
            read.normal.header.file.flags,
            ember_formats::texture::FLAG_NO_PALETTE
        );
        assert_eq!(index(&read.normal.levels[0]), material.normal_indices);
    }
}
