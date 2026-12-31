// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: golden.rs
// Brief: `ember-tex material`'s .emat for two 8x8 fixtures (tests/data/fixture_color.png, a
//        NormalGL bump in fixture_normal.png) and `ember-tex displacement`'s .edis for a 32x32
//        height map of bricks (fixture_height.png, baked at the smallest size, 128) against the
//        committed files. A golden changes only with an explained format or algorithm change:
//        rerun with EMBER_BLESS=1 to rewrite it.
// ================================================================================================

use ember_tex::{decode, displacement, material};
use std::path::PathBuf;

fn data(name: &str) -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/data")
        .join(name)
}

/// The bytes against tests/data/`file`, or written over it with EMBER_BLESS=1.
fn check_golden(got: &[u8], file: &str) {
    let path = data(file);
    if std::env::var_os("EMBER_BLESS").is_some() {
        std::fs::write(&path, got).unwrap();
        return;
    }
    let want = std::fs::read(&path)
        .unwrap_or_else(|e| panic!("{}: {e} (EMBER_BLESS=1 writes it)", path.display()));
    assert!(got == want.as_slice(), "{file} differs from the golden");
}

#[test]
fn the_material_matches_its_golden() {
    let color = decode::read(&data("fixture_color.png")).unwrap();
    let normal = decode::read(&data("fixture_normal.png")).unwrap();
    let baked = material::bake(&color, &normal, 8).unwrap();
    check_golden(&material::cook(&baked).unwrap(), "fixture.emat");
}

#[test]
fn the_displacement_matches_its_golden() {
    let height = decode::read(&data("fixture_height.png")).unwrap();
    let baked = displacement::bake(&height, 128, 0.06, 0.0625).unwrap();
    check_golden(&displacement::cook(&baked).unwrap(), "fixture.edis");
}

#[test]
fn baking_is_deterministic() {
    let color = decode::read(&data("fixture_color.png")).unwrap();
    let normal = decode::read(&data("fixture_normal.png")).unwrap();
    let a = material::bake(&color, &normal, 8).unwrap();
    let b = material::bake(&color, &normal, 8).unwrap();
    assert_eq!(a.palette, b.palette);
    assert_eq!(a.color_indices, b.color_indices);
    assert_eq!(a.normal_indices, b.normal_indices);
    assert_eq!(a.normals, b.normals);

    let height = decode::read(&data("fixture_height.png")).unwrap();
    let a = displacement::bake(&height, 128, 0.06, 0.0625).unwrap();
    let b = displacement::bake(&height, 128, 0.06, 0.0625).unwrap();
    for (x, y) in a.levels.iter().zip(&b.levels) {
        assert_eq!(x.points, y.points);
    }
    assert_eq!(a.normals, b.normals);
    assert_eq!(a.normal_indices, b.normal_indices);
}
