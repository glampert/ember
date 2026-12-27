// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: golden.rs
// Brief: A small package's bytes against tests/data/fixture.epk: the layout, the TOC order, the
//        padding and the deflate output stay what they were. EMBER_BLESS=1 rewrites it; a change
//        needs a reason (a format version bump, a new deflate level).
// ================================================================================================

use ember_formats::common::{AssetId, AssetType};
use ember_pack::{CompressionPolicy, PackageBuilder, read_package};
use std::path::Path;

fn fixture() -> Vec<u8> {
    let text: Vec<u8> = "the quick brown fox jumps over the lazy dog\n"
        .repeat(200)
        .into_bytes();
    let mut builder = PackageBuilder::new();
    builder
        .add(
            AssetId { value: 0xB0 },
            AssetType::Blob,
            text,
            CompressionPolicy::Auto,
        )
        .unwrap();
    builder
        .add(
            AssetId { value: 0xA0 },
            AssetType::Json,
            br#"{"a":1}"#.to_vec(),
            CompressionPolicy::Auto,
        )
        .unwrap();
    builder.build().unwrap()
}

#[test]
fn the_fixture_package_matches_its_golden() {
    let bytes = fixture();
    assert_eq!(bytes, fixture(), "the same entries make the same package");

    let golden = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/data/fixture.epk");
    if std::env::var_os("EMBER_BLESS").is_some() {
        std::fs::create_dir_all(golden.parent().unwrap()).unwrap();
        std::fs::write(&golden, &bytes).unwrap();
    }
    let expected =
        std::fs::read(&golden).expect("tests/data/fixture.epk (EMBER_BLESS=1 writes it)");
    assert!(
        bytes == expected,
        "the package's bytes changed: explain why, then bless"
    );

    let view = read_package(&expected).unwrap();
    assert_eq!(view.entries.len(), 2);
}
