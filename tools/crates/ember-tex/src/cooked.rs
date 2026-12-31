// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: cooked.rs
// Brief: What the cooked files ember-tex writes share: sections aligned for their consumer, unit
//        normals as f32 bit patterns, the header written last over its FileHeader's payload, and
//        the checked reads its tests use.
// ================================================================================================

use anyhow::{Result, anyhow, ensure};
use bytemuck::{CheckedBitPattern, NoUninit};
use ember_formats::common::FileHeader;
use ember_formats::layout::CppLayout;

/// A section's start in a cooked file: 16 bytes (a qword: DMA, and an embedded file's own 8).
pub const SECTION_ALIGNMENT: usize = 16;

/// Appends `bytes` at the next 16-byte boundary (zeros between); returns where they start.
pub fn put_aligned(out: &mut Vec<u8>, bytes: &[u8]) -> usize {
    out.resize(out.len().next_multiple_of(SECTION_ALIGNMENT), 0);
    let at = out.len();
    out.extend_from_slice(bytes);
    at
}

/// Appends unit normals as three f32 each, rounded to nearest from f64 (the same values a PC
/// compiler reads from their shortest literals; the EE's compiler truncates literals, so a file of
/// bit patterns is what makes both platforms agree).
pub fn put_normals(out: &mut Vec<u8>, normals: &[[f64; 3]]) {
    for n in normals {
        for c in n {
            out.extend_from_slice(&(*c as f32).to_le_bytes());
        }
    }
}

/// Writes `header` over the start of `out`, its FileHeader (reached through `file`) covering the
/// rest of the file, the rest of the header included.
pub fn finish<T: NoUninit + CppLayout>(
    out: &mut [u8],
    header: &mut T,
    file: impl Fn(&mut T) -> &mut FileHeader,
    flags: u16,
) {
    let size = std::mem::size_of::<T>();
    *file(header) = FileHeader::default();
    out[..size].copy_from_slice(bytemuck::bytes_of(header));
    *file(header) = FileHeader::for_payload::<T>(flags, &out[16..]);
    out[..size].copy_from_slice(bytemuck::bytes_of(header));
}

/// A cooked file's header, checked for its size and magic.
pub fn header<T: CheckedBitPattern + NoUninit>(file: &[u8], magic: &[u8; 4]) -> Result<T> {
    let size = std::mem::size_of::<T>();
    ensure!(
        file.len() >= size,
        "a {} file is {size} bytes at least",
        magic.escape_ascii()
    );
    ensure!(
        &file[..4] == magic,
        "not a {} file (magic)",
        magic.escape_ascii()
    );
    let aligned: Vec<u8> = file[..size].to_vec();
    bytemuck::checked::try_pod_read_unaligned::<T>(&aligned)
        .map_err(|e| anyhow!("a damaged header: {e}"))
}

/// `bytes` bytes of `file` at `offset`.
pub fn section<'a>(file: &'a [u8], offset: u32, bytes: usize, what: &str) -> Result<&'a [u8]> {
    let start = offset as usize;
    start
        .checked_add(bytes)
        .and_then(|end| file.get(start..end))
        .ok_or_else(|| anyhow!("the {what} lies outside the file"))
}

/// `count` normals of three f32 at `offset`.
pub fn normals(file: &[u8], offset: u32, count: usize) -> Result<Vec<[f32; 3]>> {
    Ok(section(file, offset, count * 12, "normals")?
        .as_chunks::<12>()
        .0
        .iter()
        .map(|n| {
            let c = |i: usize| f32::from_le_bytes([n[i], n[i + 1], n[i + 2], n[i + 3]]);
            [c(0), c(4), c(8)]
        })
        .collect())
}
