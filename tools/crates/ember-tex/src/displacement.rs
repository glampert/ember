// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displacement.rs
// Brief: A displacement map (R6, D-66): a height map baked into the points VU1's Displace program
//        moves out along a surface's normal (and the PC's displaced.vert), at four levels of
//        detail, with the relief the points leave out as a normal map of 256 k-means normals,
//        written as <stem>.displacement.cpp/.hpp holding a renderer::DisplacementImage
//        (engine/renderer/displacement_image.hpp).
//
// A surface is square and split into PATCHES x PATCHES patches. At level L a patch is L x L
// quads, so the surface has 8L + 1 points a side; a point's height is the map box-filtered over
// the level's spacing around it (a low pass, so a coarse level follows the map's shape rather
// than aliasing it), and its two gradients are the central differences of that level's own
// heights, so each level's normals match its own geometry. The heights fade to 0 towards the
// borders (smoothstep over `edge_fade` of the side) and the border points are exactly 0, so
// surfaces meeting at an edge (a cube's faces) share their border points at every level.
//
// Each level's points are patch-major, each patch's (L + 1)^2 points row by row (u across, v down
// the image) with its edge points repeated, so a patch is one DMA REF; a patch is padded with
// zero points to whole qwords (two points), which VIF1 reads as NOPs after the UNPACK. A point is
// four s16 lanes, V4_16: the height (0 to 1 as 0 to 32767), the gradients along u and v over
// `gradient_scale` (as -32767 to 32767), 0. Both platforms read a lane as value / 32768 (VU1's
// itof15), so they agree exactly.
//
// The relief is the map minus the finest level's surface (the bilinear interpolation of its
// points), as normals at `depth` (the displacement at height 1 over the side: a ratio, so it
// holds for any surface size), clustered into 256 by spherical k-means (normals.rs). A game
// scales the normals' slopes by the height it draws at (renderer::scale_relief) and lights them
// into a palette each frame, as bump-cube lights its normal maps (D-65).
// ================================================================================================

use crate::decode::Rgba;
use crate::emit::{self, Sources};
use crate::{normals, resample};
use anyhow::{Result, ensure};
use std::fmt::Write as _;
use std::path::Path;

/// Patches along each side of a surface.
pub const PATCHES: usize = 8;
/// The levels: quads along each side of a patch.
pub const LEVELS: [usize; 4] = [1, 2, 4, 8];
/// The relief's palette normals (Indexed8).
pub const NORMALS: usize = 256;
/// k-means passes at most (as material.rs).
pub const ITERATIONS: usize = 16;
/// A lane's 1.0: VU1's itof15 divides by 2^15.
pub const ONE: f64 = 32768.0;

/// A point as the program reads it: height, gradient along u, gradient along v, 0.
pub type Point = [i16; 4];

/// One level's points, patch-major and padded per patch.
pub struct Level {
    /// Quads along each side of a patch.
    pub quads: usize,
    pub points: Vec<Point>,
}

/// A baked displacement map.
pub struct Displacement {
    /// The relief map's width and height.
    pub size: usize,
    /// A gradient lane's 1.0, in height per side length (the steepest of all the levels).
    pub gradient_scale: f64,
    /// The displacement at height 1 over the side the relief's normals were made for.
    pub depth: f64,
    pub levels: Vec<Level>,
    pub normals: Vec<[f64; 3]>,
    pub normal_indices: Vec<u8>,
}

/// The points a patch of `quads` quads a side holds.
pub fn patch_points(quads: usize) -> usize {
    (quads + 1) * (quads + 1)
}

/// The points a patch takes in a level's array: whole qwords.
pub fn patch_stride(quads: usize) -> usize {
    patch_points(quads).next_multiple_of(2)
}

/// The map's first channel (a grey image's level) from 0 to 1, resized to `size` x `size` by area
/// averaging.
pub fn heights(image: &Rgba, size: usize) -> Vec<f64> {
    let grey: Vec<[f64; 1]> = image
        .pixels
        .iter()
        .map(|p| [f64::from(p[0]) / 255.0])
        .collect();
    resample::average(&grey, image.width, image.height, size, size)
        .into_iter()
        .map(|[h]| h)
        .collect()
}

fn smoothstep(x: f64) -> f64 {
    let x = x.clamp(0.0, 1.0);
    x * x * (3.0 - 2.0 * x)
}

/// `field` (`size` x `size`) faded towards its borders: each texel times the smoothstep of its
/// distance from the nearest border across and down, over `edge` of the side (0: no fade).
pub fn fade(field: &mut [f64], size: usize, edge: f64) {
    if edge <= 0.0 {
        return;
    }
    let ramp: Vec<f64> = (0..size)
        .map(|x| {
            let t = (x as f64 + 0.5) / size as f64;
            smoothstep(t.min(1.0 - t) / edge)
        })
        .collect();
    for (y, row) in field.chunks_exact_mut(size).enumerate() {
        for (value, across) in row.iter_mut().zip(&ramp) {
            *value *= across * ramp[y];
        }
    }
}

/// A summed-area table: `table[(y) * (size + 1) + x]` is the sum of the texels above and left of
/// (x, y).
fn summed_area(field: &[f64], size: usize) -> Vec<f64> {
    let stride = size + 1;
    let mut table = vec![0.0; stride * stride];
    for y in 0..size {
        let mut row = 0.0;
        for x in 0..size {
            row += field[y * size + x];
            table[(y + 1) * stride + x + 1] = table[y * stride + x + 1] + row;
        }
    }
    table
}

/// The heights at the corners of an `n` x `n` grid of cells over the field: each the mean of the
/// texels within half a cell of it (clipped to the field), the border corners 0.
fn corner_heights(table: &[f64], size: usize, n: usize) -> Vec<f64> {
    let stride = size + 1;
    let cell = size / n;
    let half = cell / 2;
    let mut out = vec![0.0; (n + 1) * (n + 1)];
    for j in 1..n {
        let (y0, y1) = (j * cell - half, j * cell + half);
        for i in 1..n {
            let (x0, x1) = (i * cell - half, i * cell + half);
            let sum = table[y1 * stride + x1] - table[y0 * stride + x1] - table[y1 * stride + x0]
                + table[y0 * stride + x0];
            out[j * (n + 1) + i] = sum / ((x1 - x0) * (y1 - y0)) as f64;
        }
    }
    out
}

/// The gradients along u and v (height per side length) of an (n + 1) x (n + 1) grid of corner
/// heights: central differences, one-sided at the borders.
fn gradients(h: &[f64], n: usize) -> (Vec<f64>, Vec<f64>) {
    let points = n + 1;
    let step = 1.0 / n as f64;
    let difference = |at: &dyn Fn(usize) -> f64, k: usize| {
        if k == 0 {
            (at(1) - at(0)) / step
        } else if k == n {
            (at(n) - at(n - 1)) / step
        } else {
            (at(k + 1) - at(k - 1)) / (2.0 * step)
        }
    };
    let mut gu = vec![0.0; points * points];
    let mut gv = vec![0.0; points * points];
    for j in 0..points {
        for i in 0..points {
            gu[j * points + i] = difference(&|k| h[j * points + k], i);
            gv[j * points + i] = difference(&|k| h[k * points + i], j);
        }
    }
    (gu, gv)
}

/// The finest level's surface at each texel's centre: the bilinear interpolation of its
/// (n + 1) x (n + 1) corner heights.
fn surface(corners: &[f64], n: usize, size: usize) -> Vec<f64> {
    let points = n + 1;
    let scale = n as f64 / size as f64;
    let mut out = Vec::with_capacity(size * size);
    for y in 0..size {
        let py = (y as f64 + 0.5) * scale;
        let (j, fy) = (
            (py as usize).min(n - 1),
            py - (py as usize).min(n - 1) as f64,
        );
        for x in 0..size {
            let px = (x as f64 + 0.5) * scale;
            let (i, fx) = (
                (px as usize).min(n - 1),
                px - (px as usize).min(n - 1) as f64,
            );
            let at = |di: usize, dj: usize| corners[(j + dj) * points + i + di];
            let top = at(0, 0) * (1.0 - fx) + at(1, 0) * fx;
            let bottom = at(0, 1) * (1.0 - fx) + at(1, 1) * fx;
            out.push(top * (1.0 - fy) + bottom * fy);
        }
    }
    out
}

/// The relief's tangent-space normals (NormalGL: +x along u, +y up the image, +z out) at `depth`:
/// normalize(-depth * dd/du, depth * dd/dv, 1), the slopes by central differences per side length.
fn relief_normals(detail: &[f64], size: usize, depth: f64) -> Vec<[f64; 3]> {
    let side = size as f64;
    let slope = |a: f64, b: f64, span: usize| (b - a) / span as f64 * side;
    let mut out = Vec::with_capacity(size * size);
    for y in 0..size {
        let (up, down) = (y.saturating_sub(1), (y + 1).min(size - 1));
        for x in 0..size {
            let (left, right) = (x.saturating_sub(1), (x + 1).min(size - 1));
            let du = slope(
                detail[y * size + left],
                detail[y * size + right],
                right - left,
            );
            let dv = slope(detail[up * size + x], detail[down * size + x], down - up);
            out.push(resample::normalize([-depth * du, depth * dv, 1.0]));
        }
    }
    out
}

fn lane(value: f64) -> i16 {
    (value * ONE).round().clamp(-32767.0, 32767.0) as i16
}

/// A level's corner heights and their gradients, (8L + 1)^2 each, row by row.
struct Grid {
    quads: usize,
    heights: Vec<f64>,
    gu: Vec<f64>,
    gv: Vec<f64>,
}

/// One level's points, patch-major, from its corner heights and gradients.
fn level_points(grid: &Grid, gradient_scale: f64) -> Vec<Point> {
    let quads = grid.quads;
    let n = PATCHES * quads;
    let points = n + 1;
    let mut out = Vec::with_capacity(PATCHES * PATCHES * patch_stride(quads));
    for py in 0..PATCHES {
        for px in 0..PATCHES {
            for j in 0..=quads {
                for i in 0..=quads {
                    let at = (py * quads + j) * points + px * quads + i;
                    out.push([
                        lane(grid.heights[at]),
                        lane(grid.gu[at] / gradient_scale),
                        lane(grid.gv[at] / gradient_scale),
                        0,
                    ]);
                }
            }
            out.resize(out.len().next_multiple_of(2), [0; 4]);
        }
    }
    out
}

/// A height map (its first channel, 0 to 1) baked at a relief size of `size` x `size` (a power of
/// two from 128 to 1024), the relief's normals made at `depth`, the heights faded over `edge_fade`
/// of the side.
pub fn bake(height: &Rgba, size: usize, depth: f64, edge_fade: f64) -> Result<Displacement> {
    ensure!(
        size.is_power_of_two() && (128..=1024).contains(&size),
        "a displacement's size is a power of two from 128 to 1024, not {size}"
    );
    ensure!(
        depth > 0.0 && depth <= 1.0,
        "a displacement's depth is above 0 and at most 1, not {depth}"
    );
    ensure!(
        (0.0..=0.5).contains(&edge_fade),
        "a displacement's edge fade is from 0 to 0.5, not {edge_fade}"
    );

    let mut field = heights(height, size);
    fade(&mut field, size, edge_fade);
    let table = summed_area(&field, size);

    let grids: Vec<Grid> = LEVELS
        .iter()
        .map(|&quads| {
            let n = PATCHES * quads;
            let heights = corner_heights(&table, size, n);
            let (gu, gv) = gradients(&heights, n);
            Grid {
                quads,
                heights,
                gu,
                gv,
            }
        })
        .collect();

    // A lane's 1.0 is the steepest gradient of any level (1 for a flat map), so none clamps.
    let steepest = grids
        .iter()
        .flat_map(|grid| grid.gu.iter().chain(&grid.gv))
        .fold(0.0f64, |m, g| m.max(g.abs()));
    let gradient_scale = if steepest > 1e-9 { steepest } else { 1.0 };

    let levels = grids
        .iter()
        .map(|grid| Level {
            quads: grid.quads,
            points: level_points(grid, gradient_scale),
        })
        .collect();

    let finest = &grids[LEVELS.len() - 1];
    let shape = surface(&finest.heights, PATCHES * finest.quads, size);
    let detail: Vec<f64> = field.iter().zip(&shape).map(|(f, s)| f - s).collect();
    let vectors = relief_normals(&detail, size, depth);
    let (normals, normal_indices) = normals::cluster(&vectors, NORMALS, ITERATIONS);

    Ok(Displacement {
        size,
        gradient_scale,
        depth,
        levels,
        normals,
        normal_indices,
    })
}

/// What the generated files name.
pub struct DisplacementOut<'a> {
    /// The symbol is `ember::displacement::k<name>`.
    pub name: &'a str,
    /// The files are `<stem>.displacement.cpp` and `.hpp`.
    pub stem: &'a str,
    /// The source's file name, for the banner.
    pub height_file: &'a str,
    pub displacement: &'a Displacement,
}

/// A float as C++ prints it back exactly: Rust's shortest round-trip form, with an `f`.
fn float_literal(value: f64) -> String {
    format!("{:?}f", value as f32)
}

fn point_rows(points: &[Point]) -> String {
    let mut out = String::with_capacity(points.len() * 24);
    for row in points.chunks(8) {
        for [h, gu, gv, w] in row {
            let _ = write!(out, "{{{h},{gu},{gv},{w}}},");
        }
        out.push('\n');
    }
    out
}

/// The C++ declaration and definition: every array aligned for DMA (64 bytes), a level's patches
/// whole qwords each.
pub fn sources(out: &DisplacementOut) -> Sources {
    let DisplacementOut {
        name,
        stem,
        height_file,
        displacement,
    } = *out;
    let symbol = format!("k{name}");
    let size = displacement.size;

    let mut header = emit::banner(&format!("{stem}.displacement.hpp"), height_file);
    let _ = write!(
        header,
        "#pragma once\n\
         \n\
         #include \"ember/engine/renderer/displacement_image.hpp\"\n\
         \n\
         namespace ember::displacement\n\
         {{\n\
         extern const renderer::DisplacementImage {symbol};\n\
         }} // namespace ember::displacement\n"
    );

    let mut arrays = String::new();
    let mut spans = String::new();
    for level in &displacement.levels {
        let _ = write!(
            arrays,
            "alignas(64) const renderer::DisplacementPoint kLevel{}[{}] = {{\n{}}};\n\n",
            level.quads,
            level.points.len(),
            point_rows(&level.points)
        );
        let _ = write!(
            spans,
            " {{ kLevel{0}, {1} }},",
            level.quads,
            level.points.len()
        );
    }

    let mut normals = String::new();
    for n in &displacement.normals {
        let _ = writeln!(
            normals,
            "    {{ {}, {}, {} }},",
            float_literal(n[0]),
            float_literal(n[1]),
            float_literal(n[2])
        );
    }

    let texels = size * size;
    let mut source = emit::banner(&format!("{stem}.displacement.cpp"), height_file);
    let _ = write!(
        source,
        "// The source's license is in its folder (ATTRIBUTION.md).\n\
         \n\
         #include \"displacement/{stem}.displacement.hpp\"\n\
         \n\
         namespace ember::displacement\n\
         {{\n\
         namespace\n\
         {{\n\
         \n\
         {arrays}\
         alignas(64) const u8 kReliefIndices[{texels}] = {{\n\
         {}}};\n\
         \n\
         const Vec3 kReliefNormals[{}] = {{\n\
         {normals}}};\n\
         \n\
         }} // namespace\n\
         \n\
         const renderer::DisplacementImage {symbol} = {{\n    \
         \"{name}\",\n    \
         {size},\n    \
         {}, {},\n    \
         {{{spans} }},\n    \
         renderer::TextureFormat::Indexed8, {{ kReliefIndices, sizeof(kReliefIndices) }}, kReliefNormals, {},\n\
         }};\n\
         \n\
         }} // namespace ember::displacement\n",
        emit::decimal_rows(&displacement.normal_indices),
        displacement.normals.len(),
        float_literal(displacement.gradient_scale),
        float_literal(displacement.depth),
        displacement.normals.len(),
    );

    Sources { header, source }
}

/// Writes `<stem>.displacement.hpp` and `.cpp` into `dir`.
pub fn write_sources(dir: &Path, out: &DisplacementOut) -> Result<()> {
    emit::write_sources(dir, out.stem, "displacement", &sources(out))
}

/// `<stem>.relief.png` (each texel's palette normal as RGB, NormalGL's encoding) and
/// `<stem>.heights.png` (the finest level's heights, grey, a pixel a point) into `dir`.
pub fn write_previews(dir: &Path, stem: &str, displacement: &Displacement) -> Result<()> {
    std::fs::create_dir_all(dir)?;
    let size = displacement.size;
    let relief: Vec<u8> = displacement
        .normal_indices
        .iter()
        .flat_map(|&i| {
            displacement.normals[usize::from(i)]
                .map(|c| ((c + 1.0) * 127.5 + 0.5).clamp(0.0, 255.0) as u8)
        })
        .collect();
    emit::write_preview(&dir.join(format!("{stem}.relief.png")), size, size, &relief)?;

    let finest = &displacement.levels[LEVELS.len() - 1];
    let n = PATCHES * finest.quads;
    let mut grey = vec![0u8; (n + 1) * (n + 1) * 3];
    for py in 0..PATCHES {
        for px in 0..PATCHES {
            let patch = &finest.points[(py * PATCHES + px) * patch_stride(finest.quads)..];
            for j in 0..=finest.quads {
                for i in 0..=finest.quads {
                    let h = f64::from(patch[j * (finest.quads + 1) + i][0]) / ONE;
                    let at = ((py * finest.quads + j) * (n + 1) + px * finest.quads + i) * 3;
                    grey[at..at + 3].fill((h * 255.0 + 0.5) as u8);
                }
            }
        }
    }
    emit::write_preview(
        &dir.join(format!("{stem}.heights.png")),
        n + 1,
        n + 1,
        &grey,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    fn image(size: usize, height: impl Fn(f64, f64) -> f64) -> Rgba {
        let mut pixels = Vec::with_capacity(size * size);
        for y in 0..size {
            for x in 0..size {
                let u = (x as f64 + 0.5) / size as f64;
                let v = (y as f64 + 0.5) / size as f64;
                let level = (height(u, v).clamp(0.0, 1.0) * 255.0).round() as u8;
                pixels.push([level, level, level, 255]);
            }
        }
        Rgba {
            width: size,
            height: size,
            pixels,
        }
    }

    fn point(d: &Displacement, level: usize, i: usize, j: usize) -> Point {
        let quads = d.levels[level].quads;
        let (px, py) = ((i / quads).min(PATCHES - 1), (j / quads).min(PATCHES - 1));
        let (li, lj) = (i - px * quads, j - py * quads);
        d.levels[level].points[(py * PATCHES + px) * patch_stride(quads) + lj * (quads + 1) + li]
    }

    #[test]
    fn patches_are_whole_qwords_of_their_points() {
        assert_eq!(LEVELS.map(patch_points), [4, 9, 25, 81], "(L + 1)^2 points");
        assert_eq!(
            LEVELS.map(patch_stride),
            [4, 10, 26, 82],
            "even: whole qwords"
        );
    }

    #[test]
    fn a_flat_map_is_flat_and_zero_at_the_borders() {
        let d = bake(&image(128, |_, _| 1.0), 128, 0.05, 0.0625).unwrap();
        assert_eq!(d.levels.len(), 4);
        for (level, quads) in d.levels.iter().zip(LEVELS) {
            assert_eq!(level.quads, quads);
            assert_eq!(level.points.len(), PATCHES * PATCHES * patch_stride(quads));
        }

        // Borders are 0 at every level; a point well inside is the full height, its gradients 0.
        for (level, &quads) in LEVELS.iter().enumerate() {
            let n = PATCHES * quads;
            for k in 0..=n {
                for (i, j) in [(k, 0), (k, n), (0, k), (n, k)] {
                    assert_eq!(point(&d, level, i, j)[0], 0, "level {level} ({i}, {j})");
                }
            }
            let centre = point(&d, level, n / 2, n / 2);
            assert_eq!(centre[0], 32767, "level {level}");
            assert_eq!((centre[1], centre[2]), (0, 0), "level {level}");
        }

        // The relief of a flat inside is flat.
        let centre = d.normal_indices[64 * 128 + 64];
        assert!(d.normals[usize::from(centre)][2] > 0.999);
    }

    #[test]
    fn a_ramp_has_its_gradient_and_sign() {
        // Height rising along u: the gradient along u is positive and the same at every level, the
        // one along v 0. No fade, so the inside follows the map.
        let d = bake(&image(256, |u, _| u), 256, 0.05, 0.0).unwrap();
        for (level, &quads) in LEVELS.iter().enumerate() {
            let n = PATCHES * quads;
            let (i, j) = (n / 2, n / 2);
            let p = point(&d, level, i, j);
            let g = f64::from(p[1]) / ONE * d.gradient_scale;
            assert!((g - 1.0).abs() < 0.02, "level {level}: {g}");
            assert_eq!(p[2], 0, "level {level}");
            let h = f64::from(p[0]) / ONE;
            assert!((h - 0.5).abs() < 0.01, "level {level}: {h}");
        }
    }

    #[test]
    fn the_relief_holds_what_the_points_leave_out() {
        // A ripple of the finest level's spacing (64 quads a side, 4 texels each): the points'
        // box filter averages it away, the relief tilts both ways along u and not along v.
        let d = bake(
            &image(256, |u, _| {
                0.5 + 0.4 * (u * std::f64::consts::TAU * 64.0).sin()
            }),
            256,
            0.05,
            0.0,
        )
        .unwrap();
        let tilts: Vec<f64> = (100..140)
            .map(|x| d.normals[usize::from(d.normal_indices[128 * 256 + x])][0])
            .collect();
        assert!(tilts.iter().any(|&t| t > 0.1) && tilts.iter().any(|&t| t < -0.1));
        assert!(
            (100..140)
                .all(|x| d.normals[usize::from(d.normal_indices[128 * 256 + x])][1].abs() < 0.1)
        );
    }

    #[test]
    fn arguments_are_checked() {
        let flat = image(128, |_, _| 0.5);
        assert!(bake(&flat, 96, 0.05, 0.0).is_err());
        assert!(bake(&flat, 2048, 0.05, 0.0).is_err());
        assert!(bake(&flat, 128, 0.0, 0.0).is_err());
        assert!(bake(&flat, 128, 0.05, 0.6).is_err());
    }

    #[test]
    fn the_generated_cpp_names_its_arrays_and_symbol() {
        let d = bake(&image(128, |u, v| u * v), 128, 0.05, 0.0625).unwrap();
        let text = sources(&DisplacementOut {
            name: "Bricks",
            stem: "bricks",
            height_file: "h.jpg",
            displacement: &d,
        });
        assert!(
            text.header
                .contains("extern const renderer::DisplacementImage kBricks;\n")
        );
        assert!(
            text.source
                .contains("#include \"displacement/bricks.displacement.hpp\"\n")
        );
        assert!(
            text.source
                .contains("alignas(64) const renderer::DisplacementPoint kLevel8[5248] = {\n")
        );
        assert!(text.source.contains(
            "{ { kLevel1, 256 }, { kLevel2, 640 }, { kLevel4, 1664 }, { kLevel8, 5248 }, },\n"
        ));
        let count = format!("kReliefNormals, {},\n}};", d.normals.len());
        assert!(text.source.contains(&count));
    }
}
