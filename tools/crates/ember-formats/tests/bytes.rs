// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: bytes.rs
// Brief: The formats' bytes as written, against vectors that engine/tests/unit/assets/
//        formats_tests.cpp checks too, so Rust and C++ are tested against each other byte for byte.
// ================================================================================================

use bytemuck::checked;
use ember_formats::common::{AssetId, AssetType, FileHeader};
use ember_formats::package::{Compression, PackageEntry, PackageHeader};

// Shared with formats_tests.cpp (kFileHeaderBytes).
const FILE_HEADER_BYTES: [u8; 16] = [
    0x45, 0x50, 0x4b, 0x47, 0x01, 0x00, 0x00, 0x00, 0x34, 0x12, 0x00, 0x00, 0xef, 0xbe, 0xad, 0xde,
];

// Shared with formats_tests.cpp (kPackageEntryBytes).
const PACKAGE_ENTRY_BYTES: [u8; 24] = [
    0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x02, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00,
    0xc8, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
];

fn file_header() -> FileHeader {
    FileHeader {
        magic: u32::from_le_bytes(*b"EPKG"),
        version: 1,
        flags: 0,
        payload_bytes: 0x1234,
        payload_hash: 0xdead_beef,
    }
}

fn package_entry() -> PackageEntry {
    PackageEntry {
        id: AssetId {
            value: 0x0123_4567_89ab_cdef,
        },
        offset_sectors: 2,
        stored_bytes: 100,
        bytes: 200,
        asset_type: AssetType::Texture,
        compression: Compression::Deflate,
        reserved: 0,
    }
}

#[test]
fn a_file_header_writes_the_shared_bytes() {
    assert_eq!(bytemuck::bytes_of(&file_header()), FILE_HEADER_BYTES);
    assert_eq!(
        checked::try_from_bytes::<FileHeader>(&FILE_HEADER_BYTES),
        Ok(&file_header())
    );
}

#[test]
fn a_package_entry_writes_the_shared_bytes() {
    assert_eq!(bytemuck::bytes_of(&package_entry()), PACKAGE_ENTRY_BYTES);

    // Reading needs the entry's 8-byte alignment (its u64 id), as the engine's loader will.
    let aligned: [u64; 3] = bytemuck::cast(PACKAGE_ENTRY_BYTES);
    let entry = checked::try_from_bytes::<PackageEntry>(bytemuck::bytes_of(&aligned));
    assert_eq!(entry, Ok(&package_entry()));
}

#[test]
fn an_enum_out_of_range_is_refused() {
    let mut bytes = PACKAGE_ENTRY_BYTES;
    bytes[20] = 200; // asset_type: no such AssetType
    let aligned: [u64; 3] = bytemuck::cast(bytes);
    assert!(checked::try_from_bytes::<PackageEntry>(bytemuck::bytes_of(&aligned)).is_err());
}

#[test]
fn a_header_covers_its_payload() {
    let payload = b"foobar";
    let header = FileHeader::for_payload::<PackageHeader>(3, payload);

    assert_eq!(header.magic.to_le_bytes(), *b"EPKG");
    assert_eq!(header.version, 1);
    assert_eq!(header.flags, 3);
    assert_eq!(header.payload_bytes, 6);
    assert_eq!(header.payload_hash, 0xbf9c_f968); // FNV-1a 32 of "foobar"
}
