// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: golden.rs
// Brief: `ember-tex material`'s output for two 8x8 fixtures (tests/data/fixture_color.png, a
//        NormalGL bump in fixture_normal.png) against the committed sources. A golden changes only
//        with an explained format or algorithm change: rerun with EMBER_BLESS=1 to rewrite it.
// ================================================================================================

use ember_tex::{decode, material};
use std::path::PathBuf;

fn data(name: &str) -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/data")
        .join(name)
}

#[test]
fn material_sources_match_the_golden() {
    let color = decode::read(&data("fixture_color.png")).unwrap();
    let normal = decode::read(&data("fixture_normal.png")).unwrap();
    let baked = material::bake(&color, &normal, 8).unwrap();
    let text = material::sources(&material::MaterialOut {
        name: "Fixture",
        stem: "fixture",
        color_file: "fixture_color.png",
        normal_file: "fixture_normal.png",
        material: &baked,
    });

    for (file, got) in [
        ("fixture.material.hpp", &text.header),
        ("fixture.material.cpp", &text.source),
    ] {
        let path = data(file);
        if std::env::var_os("EMBER_BLESS").is_some() {
            std::fs::write(&path, got).unwrap();
            continue;
        }
        let want = std::fs::read_to_string(&path)
            .unwrap_or_else(|e| panic!("{}: {e} (EMBER_BLESS=1 writes it)", path.display()));
        assert_eq!(got, &want, "{file} differs from the golden");
    }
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
}
