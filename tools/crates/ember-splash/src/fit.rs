// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fit.rs
// Brief: Scales an image into the splash box by area averaging, keeping its aspect, centred over
//        the background colour.
// ================================================================================================

use crate::decode::Rgba;

/// A picture in floating point RGB (0 to 255 per channel), row by row from the top.
pub struct Picture {
    pub width: usize,
    pub height: usize,
    pub pixels: Vec<[f64; 3]>,
}

/// For each target pixel, the (source index, weight) pairs its box covers; the weights sum to 1.
fn box_weights(source: usize, target: usize) -> Vec<Vec<(usize, f64)>> {
    let scale = source as f64 / target as f64;
    (0..target)
        .map(|t| {
            let lo = t as f64 * scale;
            let hi = lo + scale;
            let mut taps = Vec::new();
            let mut s = lo as usize;
            while (s as f64) < hi && s < source {
                let overlap = hi.min(s as f64 + 1.0) - lo.max(s as f64);
                if overlap > 0.0 {
                    taps.push((s, overlap / scale));
                }
                s += 1;
            }
            taps
        })
        .collect()
}

/// The image's size once fitted into the box, aspect kept (half-way sizes round to even).
pub fn fitted_size(
    width: usize,
    height: usize,
    box_width: usize,
    box_height: usize,
) -> (usize, usize) {
    let scale = (box_width as f64 / width as f64).min(box_height as f64 / height as f64);
    let fit = |size: usize, limit: usize| {
        ((size as f64 * scale).round_ties_even() as usize).clamp(1, limit)
    };
    (fit(width, box_width), fit(height, box_height))
}

/// The image scaled into a `box_width` x `box_height` box over `background`. The average is taken
/// on premultiplied alpha, so a transparent pixel's colour does not bleed into its neighbours.
pub fn fit(image: &Rgba, box_width: usize, box_height: usize, background: [u8; 3]) -> Picture {
    let (out_width, out_height) = fitted_size(image.width, image.height, box_width, box_height);

    let premultiplied: Vec<[f64; 4]> = image
        .pixels
        .iter()
        .map(|p| {
            let a = f64::from(p[3]) / 255.0;
            [
                f64::from(p[0]) * a,
                f64::from(p[1]) * a,
                f64::from(p[2]) * a,
                a,
            ]
        })
        .collect();

    // Narrow every row first, then shrink the columns.
    let across = box_weights(image.width, out_width);
    let mut narrowed = Vec::with_capacity(out_width * image.height);
    for row in premultiplied.chunks_exact(image.width) {
        for taps in &across {
            let mut sum = [0.0f64; 4];
            for &(s, w) in taps {
                for (total, value) in sum.iter_mut().zip(row[s]) {
                    *total += value * w;
                }
            }
            narrowed.push(sum);
        }
    }

    let [br, bg, bb] = background.map(f64::from);
    let mut picture = Picture {
        width: box_width,
        height: box_height,
        pixels: vec![[br, bg, bb]; box_width * box_height],
    };

    let down = box_weights(image.height, out_height);
    let left = (box_width - out_width) / 2;
    let top = (box_height - out_height) / 2;
    for (y, taps) in down.iter().enumerate() {
        let target = &mut picture.pixels[(top + y) * box_width + left..][..out_width];
        for (x, pixel) in target.iter_mut().enumerate() {
            let mut sum = [0.0f64; 4];
            for &(s, w) in taps {
                for (total, value) in sum.iter_mut().zip(narrowed[s * out_width + x]) {
                    *total += value * w;
                }
            }
            let a = sum[3];
            *pixel = [
                sum[0] + br * (1.0 - a),
                sum[1] + bg * (1.0 - a),
                sum[2] + bb * (1.0 - a),
            ];
        }
    }
    picture
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn box_weights_cover_each_target_once() {
        for (source, target) in [(2172, 512), (724, 171), (3, 2), (7, 7), (5, 1)] {
            let weights = box_weights(source, target);
            assert_eq!(weights.len(), target);
            for taps in &weights {
                let sum: f64 = taps.iter().map(|&(_, w)| w).sum();
                assert!((sum - 1.0).abs() < 1e-9, "{source}->{target}: {sum}");
                assert!(taps.iter().all(|&(s, _)| s < source));
            }
        }
        // Equal sizes copy each pixel.
        assert!(
            box_weights(4, 4)
                .iter()
                .enumerate()
                .all(|(t, taps)| taps == &[(t, 1.0)])
        );
    }

    #[test]
    fn the_engine_logo_fits_its_width() {
        // 2172x724 into 512x192 keeps the aspect: 512x171 (170.67 rounded).
        assert_eq!(fitted_size(2172, 724, 512, 192), (512, 171));
        assert_eq!(fitted_size(100, 1000, 512, 192), (19, 192));
        assert_eq!(fitted_size(512, 192, 512, 192), (512, 192));
    }

    #[test]
    fn the_image_is_centred_over_the_background() {
        let white = Rgba {
            width: 2,
            height: 1,
            pixels: vec![[255, 255, 255, 255]; 2],
        };
        let picture = fit(&white, 4, 4, [10, 20, 30]);
        // 2x1 fitted into 4x4 is 4x2, at rows 1 and 2.
        for y in 0..4 {
            for x in 0..4 {
                let expected = if (1..3).contains(&y) {
                    [255.0; 3]
                } else {
                    [10.0, 20.0, 30.0]
                };
                assert_eq!(picture.pixels[y * 4 + x], expected, "({x}, {y})");
            }
        }
    }

    #[test]
    fn transparency_shows_the_background_without_bleeding() {
        // Half the pixels transparent red, half opaque green: their average is half green over
        // half background, with no red.
        let image = Rgba {
            width: 2,
            height: 1,
            pixels: vec![[255, 0, 0, 0], [0, 255, 0, 255]],
        };
        let picture = fit(&image, 1, 1, [0, 0, 200]);
        let [r, g, b] = picture.pixels[0];
        assert!(r.abs() < 1e-9);
        assert!((g - 127.5).abs() < 1e-9);
        assert!((b - 100.0).abs() < 1e-9);
    }
}
