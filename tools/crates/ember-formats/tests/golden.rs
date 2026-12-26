// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: golden.rs
// Brief: The derives and the C++ generator on a fixture module that uses what the real formats
//        do not yet (arrays, signed and float fields, a nested non-format struct, a u16 enum),
//        against tests/data/fixture.hpp. Run with EMBER_BLESS=1 to rewrite it, then read the diff.
// ================================================================================================

use bytemuck::{CheckedBitPattern, NoUninit, Pod, Zeroable};
use ember_formats::codegen::generate;
use ember_formats::common::FileHeader;
use ember_formats::layout::{Constant, CppLayout, CppTypeRef, Item, Module};
use ember_formats::{CppEnum, CppLayout};
use std::path::Path;

/// A fixture's kind of thing.
#[repr(u16)]
#[derive(Clone, Copy, Debug, NoUninit, CheckedBitPattern, CppEnum)]
#[allow(dead_code)] // the variants are only described, never built
enum Shape {
    Point = 0,
    /// Two points.
    Segment = 2,
    Polygon,
}

/// A position. Pod, not only NoUninit: bytemuck takes arrays of Pod elements only.
#[repr(C)]
#[derive(Clone, Copy, Debug, Pod, Zeroable, CppLayout)]
struct Point {
    x: f32,
    y: f32,
}

/// The fixture's header.
#[repr(C)]
#[derive(Clone, Copy, Debug, NoUninit, CheckedBitPattern, CppLayout)]
#[cpp(format = "Fixture", magic = "EFIX", version = 3)]
struct FixtureHeader {
    file: FileHeader,
    /// Corners, in order.
    corners: [Point; 4],
    shape: Shape,
    offset: i16,
    grid: [[u8; 2]; 3],
    reserved: [u8; 2],
}

fn fixture_modules() -> Vec<Module> {
    vec![
        ember_formats::common::module(),
        Module {
            name: "fixture",
            brief: &["A fixture for the generator's golden test."],
            uses: &["common"],
            constants: vec![Constant {
                name: "kFixtureLimit",
                ty: "u16",
                value: 300,
                doc: &["The most of something."],
            }],
            items: vec![
                Item::of_enum::<Shape>(),
                Item::of_struct::<Point>(),
                Item::of_struct::<FixtureHeader>(),
            ],
        },
    ]
}

#[test]
fn the_derive_describes_the_rust_layout() {
    let layout = FixtureHeader::layout();
    assert_eq!(layout.size, std::mem::size_of::<FixtureHeader>());
    assert_eq!(layout.fields.len(), 6);
    assert_eq!(layout.fields[1].name, "corners");
    assert_eq!(layout.fields[1].offset, 16);
    assert_eq!(layout.fields[1].doc, vec!["Corners, in order."]);
    assert_eq!(
        layout.fields[5].ty,
        CppTypeRef::Array(Box::new(CppTypeRef::Scalar("u8")), 2)
    );
    assert_eq!(layout.fields[4].ty.extents(), "[3][2]");

    let format = layout.format.expect("FixtureHeader is a format");
    assert_eq!(
        (format.name, format.magic, format.version),
        ("Fixture", *b"EFIX", 3)
    );
}

#[test]
fn the_fixture_header_matches_its_golden() {
    let files = generate(&fixture_modules());
    let fixture = files
        .iter()
        .find(|f| f.name == "fixture.hpp")
        .expect("fixture.hpp");

    let golden = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/data/fixture.hpp");
    if std::env::var_os("EMBER_BLESS").is_some() {
        std::fs::write(&golden, &fixture.contents).unwrap();
    }
    let expected =
        std::fs::read_to_string(&golden).expect("tests/data/fixture.hpp (EMBER_BLESS=1 writes it)");
    assert_eq!(
        fixture.contents, expected,
        "the generated fixture.hpp changed: read the diff, then bless"
    );
}
