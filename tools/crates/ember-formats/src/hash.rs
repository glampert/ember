// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: hash.rs
// Brief: FNV-1a 32 and 64, bit for bit engine/hash.hpp's fnv1a32/fnv1a64: the payload checksum
//        every cooked file carries, and AssetIds.
// ================================================================================================

pub const FNV1A32_BASIS: u32 = 2_166_136_261;
pub const FNV1A32_PRIME: u32 = 16_777_619;
pub const FNV1A64_BASIS: u64 = 14_695_981_039_346_656_037;
pub const FNV1A64_PRIME: u64 = 1_099_511_628_211;

/// Continues `hash` over `bytes` (start from FNV1A32_BASIS).
pub const fn fnv1a32_continue(mut hash: u32, bytes: &[u8]) -> u32 {
    let mut i = 0;
    while i < bytes.len() {
        hash = (hash ^ bytes[i] as u32).wrapping_mul(FNV1A32_PRIME);
        i += 1;
    }
    hash
}

pub const fn fnv1a32(bytes: &[u8]) -> u32 {
    fnv1a32_continue(FNV1A32_BASIS, bytes)
}

pub const fn fnv1a64_byte(hash: u64, byte: u8) -> u64 {
    (hash ^ byte as u64).wrapping_mul(FNV1A64_PRIME)
}

pub const fn fnv1a64(bytes: &[u8]) -> u64 {
    let mut hash = FNV1A64_BASIS;
    let mut i = 0;
    while i < bytes.len() {
        hash = fnv1a64_byte(hash, bytes[i]);
        i += 1;
    }
    hash
}

#[cfg(test)]
mod tests {
    use super::*;

    // The published FNV-1a test vectors (Fowler, Noll, Vo: "a" and "foobar").
    #[test]
    fn matches_the_published_vectors() {
        assert_eq!(fnv1a32(b""), 0x811c_9dc5);
        assert_eq!(fnv1a32(b"a"), 0xe40c_292c);
        assert_eq!(fnv1a32(b"foobar"), 0xbf9c_f968);
        assert_eq!(fnv1a64(b""), 0xcbf2_9ce4_8422_2325);
        assert_eq!(fnv1a64(b"a"), 0xaf63_dc4c_8601_ec8c);
        assert_eq!(fnv1a64(b"foobar"), 0x8594_4171_f739_67e8);
    }

    #[test]
    fn continues_across_pieces() {
        assert_eq!(
            fnv1a32_continue(fnv1a32(b"foo"), b"bar"),
            fnv1a32(b"foobar")
        );
    }
}
