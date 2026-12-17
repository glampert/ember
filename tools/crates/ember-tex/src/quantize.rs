// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: quantize.rs
// Brief: Median cut picks a palette and k-means refines it; Floyd-Steinberg (the splash) or the
//        nearest colour (textures) maps the picture onto it; the GS's CSM1 CLUT order.
// ================================================================================================

use crate::resample::Picture;
use std::collections::HashMap;

/// One histogram entry: a colour and how many pixels have it.
type Entry = ([u8; 3], u64);

/// Up to `count` colours for the picture by median cut: the box whose widest channel range times
/// its population is largest splits at its population median, until there are `count` boxes or
/// none can split. Each colour is its box's population-weighted mean. Missing entries are black.
///
/// Ties resolve by first seen (the histogram keeps the order colours appear in, the sort is
/// stable), so the same picture always gives the same palette.
pub fn median_cut(picture: &Picture, count: usize) -> Vec<[u8; 3]> {
    let mut histogram: Vec<Entry> = Vec::new();
    let mut slots: HashMap<[u8; 3], usize> = HashMap::new();
    for p in &picture.pixels {
        let key = p.map(|v| ((v + 0.5) as u32).min(255) as u8);
        let slot = *slots.entry(key).or_insert_with(|| {
            histogram.push((key, 0));
            histogram.len() - 1
        });
        histogram[slot].1 += 1;
    }

    let mut boxes = vec![histogram];
    while boxes.len() < count {
        let mut best: Option<(u64, usize, usize)> = None;
        for (index, entries) in boxes.iter().enumerate() {
            if entries.len() < 2 {
                continue;
            }
            let ranges: [u64; 3] = std::array::from_fn(|k| {
                let low = entries.iter().map(|e| e.0[k]).min().unwrap_or(0);
                let high = entries.iter().map(|e| e.0[k]).max().unwrap_or(0);
                u64::from(high - low)
            });
            // The first widest channel.
            let channel = (1..3).fold(0, |c, k| if ranges[k] > ranges[c] { k } else { c });
            let score = ranges[channel] * entries.iter().map(|e| e.1).sum::<u64>();
            if best.is_none_or(|(s, _, _)| score > s) {
                best = Some((score, index, channel));
            }
        }
        let Some((score, index, channel)) = best else {
            break;
        };
        if score == 0 {
            break;
        }

        let mut entries = boxes.remove(index);
        entries.sort_by_key(|e| e.0[channel]);
        let total: u64 = entries.iter().map(|e| e.1).sum();
        let mut running = 0;
        let mut split = 1;
        for (i, e) in entries.iter().enumerate() {
            running += e.1;
            if 2 * running >= total {
                split = (i + 1).clamp(1, entries.len() - 1);
                break;
            }
        }
        let upper = entries.split_off(split);
        boxes.push(entries);
        boxes.push(upper);
    }

    let mut palette: Vec<[u8; 3]> = boxes
        .iter()
        .map(|entries| {
            let total = entries.iter().map(|e| e.1).sum::<u64>() as f64;
            std::array::from_fn(|k| {
                let sum: u64 = entries.iter().map(|e| u64::from(e.0[k]) * e.1).sum();
                (sum as f64 / total + 0.5) as u8
            })
        })
        .collect();
    palette.resize(count, [0, 0, 0]);
    palette
}

/// Floyd-Steinberg: each pixel to its nearest palette colour (squared RGB distance, first wins a
/// tie), its error passed on 7/16 right, 3/16 down-left, 5/16 down, 1/16 down-right.
///
/// The nearest colour is cached per 6-bit cell of the colour cube, keyed on the first pixel
/// that lands in it. A cell is 4 levels wide, so the cost is at most a neighbouring entry, and it
/// makes a 512x192 picture against 256 colours a fraction of a second.
pub fn dither(picture: &Picture, palette: &[[u8; 3]]) -> Vec<u8> {
    let nearest = |c: [f64; 3]| -> u8 {
        let mut best = 0;
        let mut best_distance = f64::INFINITY;
        for (i, p) in palette.iter().enumerate() {
            let d: f64 = (0..3)
                .map(|k| (f64::from(p[k]) - c[k]) * (f64::from(p[k]) - c[k]))
                .sum();
            if d < best_distance {
                best = i;
                best_distance = d;
            }
        }
        best as u8
    };

    let width = picture.width;
    let mut work = picture.pixels.clone();
    let mut cache: HashMap<[u32; 3], u8> = HashMap::new();
    let mut indices = vec![0u8; work.len()];

    const SPREAD: [(isize, usize, f64); 4] = [
        (1, 0, 7.0 / 16.0),
        (-1, 1, 3.0 / 16.0),
        (0, 1, 5.0 / 16.0),
        (1, 1, 1.0 / 16.0),
    ];

    for y in 0..picture.height {
        for x in 0..width {
            let colour = work[y * width + x].map(|v| v.clamp(0.0, 255.0));
            let key = colour.map(|v| (v as u32) >> 2);
            let index = *cache.entry(key).or_insert_with(|| nearest(colour));
            indices[y * width + x] = index;

            let chosen = palette[usize::from(index)];
            let error: [f64; 3] = std::array::from_fn(|k| colour[k] - f64::from(chosen[k]));
            for (dx, dy, share) in SPREAD {
                let Some(nx) = x.checked_add_signed(dx).filter(|&nx| nx < width) else {
                    continue;
                };
                let ny = y + dy;
                if ny >= picture.height {
                    continue;
                }
                let target = &mut work[ny * width + nx];
                for k in 0..3 {
                    target[k] += error[k] * share;
                }
            }
        }
    }
    indices
}

/// The picture's distinct colours (rounded to 8 bits) and their counts, in the order they appear.
fn histogram(picture: &Picture) -> Vec<Entry> {
    let mut entries: Vec<Entry> = Vec::new();
    let mut slots: HashMap<[u8; 3], usize> = HashMap::new();
    for p in &picture.pixels {
        let key = p.map(|v| ((v + 0.5).clamp(0.0, 255.0)) as u8);
        let slot = *slots.entry(key).or_insert_with(|| {
            entries.push((key, 0));
            entries.len() - 1
        });
        entries[slot].1 += 1;
    }
    entries
}

fn distance(a: [f64; 3], b: [f64; 3]) -> f64 {
    (0..3).map(|k| (a[k] - b[k]) * (a[k] - b[k])).sum()
}

/// The nearest of `centres` to `c` (squared RGB distance; the first wins a tie).
fn nearest_centre(c: [f64; 3], centres: &[[f64; 3]]) -> usize {
    let mut best = 0;
    let mut best_distance = f64::INFINITY;
    for (i, &centre) in centres.iter().enumerate() {
        let d = distance(c, centre);
        if d < best_distance {
            best = i;
            best_distance = d;
        }
    }
    best
}

/// Lloyd's k-means from `palette`: every distinct colour of the picture to its nearest centre,
/// each centre to its colours' population-weighted mean, until no colour changes centre or
/// `iterations` have run. A centre that loses every colour keeps its place. Deterministic: the
/// histogram keeps the order colours appear in, and sums run in that order.
pub fn kmeans(picture: &Picture, palette: &[[u8; 3]], iterations: usize) -> Vec<[u8; 3]> {
    let entries = histogram(picture);
    let mut centres: Vec<[f64; 3]> = palette.iter().map(|c| c.map(f64::from)).collect();
    let mut assigned = vec![usize::MAX; entries.len()];

    for _ in 0..iterations {
        let mut changed = false;
        for (slot, entry) in entries.iter().enumerate() {
            let centre = nearest_centre(entry.0.map(f64::from), &centres);
            changed |= assigned[slot] != centre;
            assigned[slot] = centre;
        }
        if !changed {
            break;
        }

        let mut sums = vec![[0.0f64; 3]; centres.len()];
        let mut counts = vec![0u64; centres.len()];
        for (entry, &centre) in entries.iter().zip(&assigned) {
            for k in 0..3 {
                sums[centre][k] += f64::from(entry.0[k]) * entry.1 as f64;
            }
            counts[centre] += entry.1;
        }
        for ((centre, sum), count) in centres.iter_mut().zip(&sums).zip(&counts) {
            if *count > 0 {
                *centre = sum.map(|s| s / *count as f64);
            }
        }
    }

    centres
        .iter()
        .map(|c| c.map(|v| (v + 0.5).clamp(0.0, 255.0) as u8))
        .collect()
}

/// Each pixel's nearest palette colour (squared RGB distance; the first wins a tie), with no
/// dithering: a texture's dither does not survive bilinear magnification (gs-renderer.md).
pub fn nearest_indices(picture: &Picture, palette: &[[u8; 3]]) -> Vec<u8> {
    let centres: Vec<[f64; 3]> = palette.iter().map(|c| c.map(f64::from)).collect();
    let mut cache: HashMap<[u8; 3], u8> = HashMap::new();
    picture
        .pixels
        .iter()
        .map(|p| {
            let key = p.map(|v| ((v + 0.5).clamp(0.0, 255.0)) as u8);
            *cache
                .entry(key)
                .or_insert_with(|| nearest_centre(key.map(f64::from), &centres) as u8)
        })
        .collect()
}

/// The picture's total squared error against a palette, each pixel at its nearest colour.
pub fn squared_error(picture: &Picture, palette: &[[u8; 3]]) -> f64 {
    let indices = nearest_indices(picture, palette);
    picture
        .pixels
        .iter()
        .zip(&indices)
        .map(|(p, &i)| distance(*p, palette[usize::from(i)].map(f64::from)))
        .sum()
}

/// The GS's CSM1 CLUT order: in every 32 entries the two middle blocks of 8 swap (gs-renderer.md).
/// Its own inverse.
pub fn csm1_index(index: usize) -> usize {
    (index & !0x18) | ((index & 0x08) << 1) | ((index & 0x10) >> 1)
}

/// The CLUT as the GS reads a PSMCT32 one: R in the low byte, alpha 0x80 (1.0), CSM1 order.
pub fn gs_clut(palette: &[[u8; 3]]) -> Vec<u32> {
    const ALPHA_OPAQUE: u32 = 0x80;
    let mut clut = vec![0u32; palette.len()];
    for (index, [r, g, b]) in palette.iter().enumerate() {
        clut[csm1_index(index)] =
            u32::from(*r) | (u32::from(*g) << 8) | (u32::from(*b) << 16) | (ALPHA_OPAQUE << 24);
    }
    clut
}

#[cfg(test)]
mod tests {
    use super::*;

    fn picture(width: usize, height: usize, pixels: &[[u8; 3]]) -> Picture {
        Picture {
            width,
            height,
            pixels: pixels.iter().map(|p| p.map(f64::from)).collect(),
        }
    }

    #[test]
    fn few_colours_are_kept_exactly() {
        let colours = [[255, 0, 0], [0, 255, 0], [0, 0, 255], [10, 20, 30]];
        let image = picture(4, 1, &colours);
        let palette = median_cut(&image, 256);
        assert_eq!(palette.len(), 256);
        for c in colours {
            assert!(palette.contains(&c), "{c:?} missing");
        }

        // Exact colours dither to themselves with no error to spread.
        let indices = dither(&image, &palette);
        for (i, c) in colours.iter().enumerate() {
            assert_eq!(palette[usize::from(indices[i])], *c);
        }
    }

    #[test]
    fn one_colour_is_one_entry() {
        let image = picture(3, 2, &[[7, 7, 7]; 6]);
        let palette = median_cut(&image, 4);
        assert_eq!(palette, vec![[7, 7, 7], [0, 0, 0], [0, 0, 0], [0, 0, 0]]);
    }

    #[test]
    fn the_cut_splits_the_widest_channel_at_its_median() {
        // Green spans the most: the first cut separates dark from light green, each averaged.
        let image = picture(4, 1, &[[0, 0, 0], [2, 10, 0], [0, 200, 0], [2, 210, 0]]);
        let mut palette = median_cut(&image, 2);
        palette.sort();
        assert_eq!(palette, vec![[1, 5, 0], [1, 205, 0]]);
    }

    #[test]
    fn dithering_keeps_the_mean_of_a_flat_field() {
        // Mid grey from black and white averages close to mid grey.
        let image = picture(64, 64, &[[128, 128, 128]; 64 * 64]);
        let palette = [[0, 0, 0], [255, 255, 255]];
        let indices = dither(&image, &palette);
        let white = indices.iter().filter(|&&i| i == 1).count() as f64;
        let mean = white * 255.0 / (64.0 * 64.0);
        assert!((mean - 128.0).abs() < 2.0, "{mean}");
    }

    #[test]
    fn kmeans_finds_separated_clusters() {
        // Two tight clusters, seeded badly (both centres in the first): k-means moves one over.
        let mut pixels = Vec::new();
        for i in 0..8u8 {
            pixels.push([10 + i, 10, 10]);
            pixels.push([200, 200 + i, 200]);
        }
        let image = picture(16, 1, &pixels);
        let palette = kmeans(&image, &[[10, 10, 10], [12, 10, 10]], 16);
        let mut sorted = palette.clone();
        sorted.sort();
        assert_eq!(sorted, vec![[14, 10, 10], [200, 204, 200]]);

        let indices = nearest_indices(&image, &palette);
        assert_ne!(indices[0], indices[1]);
        assert!(indices.iter().step_by(2).all(|&i| i == indices[0]));
    }

    #[test]
    fn kmeans_is_never_worse_than_its_seed() {
        // A gradient with more colours than the palette holds.
        let pixels: Vec<[u8; 3]> = (0..256u32)
            .map(|i| [i as u8, (i * 7 % 256) as u8, (255 - i) as u8])
            .collect();
        let image = picture(16, 16, &pixels);
        let seed = median_cut(&image, 16);
        let refined = kmeans(&image, &seed, 16);
        assert!(squared_error(&image, &refined) <= squared_error(&image, &seed));
        assert_eq!(kmeans(&image, &seed, 16), refined); // deterministic
    }

    #[test]
    fn csm1_swaps_the_middle_blocks() {
        assert_eq!(csm1_index(0), 0);
        assert_eq!(csm1_index(8), 16);
        assert_eq!(csm1_index(16), 8);
        assert_eq!(csm1_index(24), 24);
        assert_eq!(csm1_index(32 + 9), 32 + 17);
        for i in 0..256 {
            assert_eq!(csm1_index(csm1_index(i)), i);
        }
    }

    #[test]
    fn the_clut_is_gs_ordered_psmct32() {
        let mut palette = vec![[0u8; 3]; 32];
        palette[8] = [0x11, 0x22, 0x33];
        let clut = gs_clut(&palette);
        assert_eq!(clut[16], 0x8033_2211);
        assert_eq!(clut[8], 0x8000_0000);
    }
}
