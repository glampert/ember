// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: normals.rs
// Brief: A tangent-space normal map as a palette of unit normals and an index a texel (D-64):
//        bump-cube lights the palette on the EE every frame, so the relief costs 256 lightings, not
//        one a texel.
//
// The map is NormalGL (ambientCG's): RGB = (n + 1) / 2 with +x along u (right), +y up the image
// (towards -v) and +z out of the surface. The normals are clustered by spherical k-means: seeds
// from a median cut over the normals as colours, each normal to the centre of the largest dot
// product, each centre the renormalized sum of its normals.
// ================================================================================================

use crate::decode::Rgba;
use crate::quantize;
use crate::resample::{Picture, normalize};
use std::collections::HashMap;

/// The map's texels as unit vectors (a texel of length 0 becomes +z).
pub fn decode_normals(image: &Rgba) -> Vec<[f64; 3]> {
    image
        .pixels
        .iter()
        .map(|p| normalize([0, 1, 2].map(|k| f64::from(p[k]) / 255.0 * 2.0 - 1.0)))
        .collect()
}

fn dot(a: [f64; 3], b: [f64; 3]) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

/// The centre a normal belongs to: the largest dot product (the smallest angle), the first on a tie.
fn nearest(n: [f64; 3], centres: &[[f64; 3]]) -> usize {
    let mut best = 0;
    let mut best_dot = f64::NEG_INFINITY;
    for (i, &centre) in centres.iter().enumerate() {
        let d = dot(n, centre);
        if d > best_dot {
            best = i;
            best_dot = d;
        }
    }
    best
}

/// A normal as the 8-bit key it is clustered by: what a normal map's texel would hold.
fn key(n: [f64; 3]) -> [u8; 3] {
    n.map(|c| ((c + 1.0) * 127.5 + 0.5).clamp(0.0, 255.0) as u8)
}

fn from_key(key: [u8; 3]) -> [f64; 3] {
    normalize(key.map(|c| f64::from(c) / 255.0 * 2.0 - 1.0))
}

/// `count` unit normals for the map and each texel's index (spherical k-means, at most
/// `iterations` passes, stopping once no normal changes centre). The normals are clustered by
/// their 8-bit keys, weighted by how many texels share one, so the cost follows the map's
/// variety, not its size. Deterministic: keys keep the order they appear in.
pub fn cluster(normals: &[[f64; 3]], count: usize, iterations: usize) -> (Vec<[f64; 3]>, Vec<u8>) {
    assert!(
        count > 0 && count <= 256,
        "a palette holds 1 to 256 normals"
    );

    let mut entries: Vec<([u8; 3], u64)> = Vec::new();
    let mut slots: HashMap<[u8; 3], usize> = HashMap::new();
    let mut texel_slots = Vec::with_capacity(normals.len());
    for &n in normals {
        let k = key(n);
        let slot = *slots.entry(k).or_insert_with(|| {
            entries.push((k, 0));
            entries.len() - 1
        });
        entries[slot].1 += 1;
        texel_slots.push(slot);
    }

    // Seeds: a median cut over the keys as colours, so dense regions of the sphere get more.
    let as_picture = Picture {
        width: normals.len(),
        height: 1,
        pixels: normals.iter().map(|&n| key(n).map(f64::from)).collect(),
    };
    let mut centres: Vec<[f64; 3]> = quantize::median_cut(&as_picture, count)
        .into_iter()
        .map(from_key)
        .collect();

    let vectors: Vec<[f64; 3]> = entries.iter().map(|e| from_key(e.0)).collect();
    let mut assigned = vec![usize::MAX; entries.len()];
    for _ in 0..iterations {
        let mut changed = false;
        for (slot, &v) in vectors.iter().enumerate() {
            let centre = nearest(v, &centres);
            changed |= assigned[slot] != centre;
            assigned[slot] = centre;
        }
        if !changed {
            break;
        }

        let mut sums = vec![[0.0f64; 3]; centres.len()];
        for ((v, entry), &centre) in vectors.iter().zip(&entries).zip(&assigned) {
            for k in 0..3 {
                sums[centre][k] += v[k] * entry.1 as f64;
            }
        }
        for (centre, sum) in centres.iter_mut().zip(&sums) {
            if dot(*sum, *sum) > 1e-24 {
                *centre = normalize(*sum);
            }
        }
    }

    // Each texel's index: its key's centre after the last pass.
    let key_index: Vec<u8> = vectors
        .iter()
        .map(|&v| nearest(v, &centres) as u8)
        .collect();
    let indices = texel_slots.iter().map(|&slot| key_index[slot]).collect();
    (centres, indices)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn normalgl_decodes_up_and_right() {
        // Flat (128, 128, 255) is +z; red full is +x; green full is +y (up the image).
        let image = Rgba {
            width: 3,
            height: 1,
            pixels: vec![
                [128, 128, 255, 255],
                [255, 128, 128, 255],
                [128, 255, 128, 255],
            ],
        };
        let n = decode_normals(&image);
        assert!(n[0][2] > 0.999);
        assert!(n[1][0] > 0.999);
        assert!(n[2][1] > 0.999);
    }

    #[test]
    fn clusters_take_the_closest_normals() {
        // Normals tilted 20 degrees towards +x and towards -y: two clusters.
        let (s, c) = (20f64.to_radians().sin(), 20f64.to_radians().cos());
        let mut normals = Vec::new();
        for i in 0..32 {
            let wobble = f64::from(i % 4) * 0.01;
            normals.push(normalize([s + wobble, 0.0, c]));
            normals.push(normalize([0.0, -s - wobble, c]));
        }
        let (centres, indices) = cluster(&normals, 2, 32);
        assert_eq!(centres.len(), 2);
        for (n, &i) in normals.iter().zip(&indices) {
            let centre = centres[usize::from(i)];
            let length = dot(centre, centre).sqrt();
            assert!((length - 1.0).abs() < 1e-9, "centres are unit");
            assert!(dot(*n, centre) > 0.99, "{n:?} at {centre:?}");
        }
        assert_ne!(indices[0], indices[1]);
        assert_eq!(cluster(&normals, 2, 32).1, indices); // deterministic
    }
}
