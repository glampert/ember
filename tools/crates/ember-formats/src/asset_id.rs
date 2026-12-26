// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: asset_id.rs
// Brief: Asset paths and the AssetIds made from them: FNV-1a 64 of the path relative to the asset
//        root, with `\` read as `/` and ASCII letters lowercased. engine/assets/asset_id.hpp does
//        the same while it hashes, so a game names an asset by its path at compile time.
//
// Lowercasing makes a content tree give the same IDs on macOS (case-insensitive by default) and
// Linux. A path that could name a file two ways (`./a`, `a//b`, `a/../b`, a trailing `/`) is
// refused rather than cleaned up: the engine side cannot clean it at compile time, and two
// spellings of one asset would be two IDs.
// ================================================================================================

use crate::common::AssetId;
use crate::hash::FNV1A64_BASIS;
use crate::hash::fnv1a64_byte;

#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum AssetPathError {
    #[error("an asset path cannot be empty")]
    Empty,
    #[error("asset path `{0}` is absolute: asset paths are relative to the asset root")]
    Absolute(String),
    #[error("asset path `{0}` has an empty, `.` or `..` component: name each asset one way")]
    BadComponent(String),
}

/// The byte the hash takes for `byte`: `\` as `/`, `A`-`Z` as `a`-`z`, the rest as they are.
const fn normalized(byte: u8) -> u8 {
    match byte {
        b'\\' => b'/',
        b'A'..=b'Z' => byte + (b'a' - b'A'),
        _ => byte,
    }
}

/// Checks that `path` names its asset one way. `\` counts as `/`.
pub fn check_asset_path(path: &str) -> Result<(), AssetPathError> {
    if path.is_empty() {
        return Err(AssetPathError::Empty);
    }

    let unified: String = path.bytes().map(|b| normalized(b) as char).collect();
    if unified.starts_with('/') || unified.contains(':') {
        return Err(AssetPathError::Absolute(path.to_string()));
    }
    if unified
        .split('/')
        .any(|c| c.is_empty() || c == "." || c == "..")
    {
        return Err(AssetPathError::BadComponent(path.to_string()));
    }

    Ok(())
}

/// The path as it is hashed: `/` separators, lowercase ASCII.
pub fn normalize_asset_path(path: &str) -> Result<String, AssetPathError> {
    check_asset_path(path)?;
    let bytes: Vec<u8> = path.bytes().map(normalized).collect();
    // Only ASCII bytes change, so the result is still UTF-8.
    Ok(String::from_utf8(bytes).expect("ASCII-only changes keep UTF-8 valid"))
}

/// The AssetId of the asset at `path` (relative to the asset root).
pub fn asset_id(path: &str) -> Result<AssetId, AssetPathError> {
    check_asset_path(path)?;
    let value = path.bytes().fold(FNV1A64_BASIS, |hash, byte| {
        fnv1a64_byte(hash, normalized(byte))
    });
    Ok(AssetId { value })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// Shared with engine/tests/unit/assets/asset_id_tests.cpp: both sides check these values.
    pub(crate) const VECTORS: &[(&str, u64)] = &[
        ("textures/bricks.png", 0xc5cb_0fb0_884c_b3f9),
        ("Textures\\Bricks.PNG", 0xc5cb_0fb0_884c_b3f9),
        ("levels/graybox/graybox.gltf", 0x2c85_5dad_8370_5415),
        ("a", 0xaf63_dc4c_8601_ec8c),
    ];

    #[test]
    fn hashes_the_shared_vectors() {
        for &(path, expected) in VECTORS {
            assert_eq!(asset_id(path).unwrap().value, expected, "{path}");
        }
    }

    #[test]
    fn spellings_of_one_path_share_an_id() {
        assert_eq!(
            asset_id("Textures\\Bricks.PNG"),
            asset_id("textures/bricks.png")
        );
        assert_eq!(normalize_asset_path("A\\B.Png").unwrap(), "a/b.png");
        assert_eq!(normalize_asset_path("Café/É.png").unwrap(), "café/É.png");
    }

    #[test]
    fn refuses_paths_with_two_spellings() {
        assert_eq!(asset_id(""), Err(AssetPathError::Empty));
        for path in ["/a/b", "\\a", "c:/a", "C:\\a"] {
            assert_eq!(
                asset_id(path),
                Err(AssetPathError::Absolute(path.to_string())),
                "{path}"
            );
        }
        for path in ["./a", "a/./b", "a/../b", "..", "a//b", "a/", "a\\\\b"] {
            assert_eq!(
                asset_id(path),
                Err(AssetPathError::BadComponent(path.to_string())),
                "{path}"
            );
        }
    }
}
