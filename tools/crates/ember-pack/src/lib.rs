// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: ember-pack: `.epk` packages (streaming.md §2, D-68). PackageBuilder lays cooked entries
//        out in the order they were added (the order the game reads them), each from a 2048-byte
//        sector, deflated where that pays; read_package checks a package the way the engine's
//        assets::Package does, for the tests and `ember-cook list`.
//
//   sector 0   PackageHeader (32 B), then the TOC: entry_count PackageEntry (24 B), sorted by id
//   sector N   the entries in add order, each sector aligned; padding is zeros
//
// The header's FileHeader covers what follows it, as every cooked file's does: the rest of the
// header and the TOC (payload_bytes is 16 + entry_count * 24).
//
// Deflate is raw deflate (no zlib header), what the engine's compression::Inflater reads, at a
// fixed level so the same entries always make the same package.
// ================================================================================================

use ember_formats::common::{AssetId, AssetType, FileHeader};
use ember_formats::hash::fnv1a32;
use ember_formats::layout::CppLayout;
use ember_formats::package::{Compression, PackageEntry, PackageHeader, SECTOR_BYTES};
use std::collections::HashSet;

/// miniz's levels go to 10; 9 is the best ratio before its slowest mode.
const DEFLATE_LEVEL: u8 = 9;

const SECTOR: usize = SECTOR_BYTES as usize;
const HEADER_BYTES: usize = std::mem::size_of::<PackageHeader>();
const ENTRY_BYTES: usize = std::mem::size_of::<PackageEntry>();
const FILE_HEADER_BYTES: usize = std::mem::size_of::<FileHeader>();
/// The payload a package's FileHeader covers, before the TOC: the rest of its header.
const HEADER_TAIL_BYTES: usize = HEADER_BYTES - FILE_HEADER_BYTES;

#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum PackError {
    #[error("asset {0:#018x} is in the package twice")]
    DuplicateId(u64),
    #[error("asset {0:#018x} is empty: every entry is a cooked file with a header")]
    EmptyEntry(u64),
    #[error("the package would pass 4 GiB")]
    TooLarge,
    #[error("not a package: {0}")]
    BadHeader(String),
    #[error("damaged TOC: {0}")]
    BadToc(String),
    #[error("entry {id:#018x}: {reason}")]
    BadEntry { id: u64, reason: String },
}

/// Whether an entry is stored deflated.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum CompressionPolicy {
    /// Deflated when that saves at least a sector and an eighth of the entry: smaller saves cost
    /// more EE inflate time than the read time they save on a slow device.
    #[default]
    Auto,
    Never,
    Always,
}

/// `bytes` as raw deflate.
pub fn deflate(bytes: &[u8]) -> Vec<u8> {
    miniz_oxide::deflate::compress_to_vec(bytes, DEFLATE_LEVEL)
}

/// A cooked file as it will be stored: what a cook cache can keep, compression decided.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Prepared {
    pub compression: Compression,
    pub stored: Vec<u8>,
    /// The cooked file's size (inflated).
    pub bytes: usize,
}

/// `cooked` stored under `policy`.
pub fn prepare(cooked: Vec<u8>, policy: CompressionPolicy) -> Prepared {
    let bytes = cooked.len();
    let (compression, stored) = choose_storage(cooked, policy);
    Prepared {
        compression,
        stored,
        bytes,
    }
}

/// How `bytes` is stored under `policy`, and the stored bytes.
pub fn choose_storage(bytes: Vec<u8>, policy: CompressionPolicy) -> (Compression, Vec<u8>) {
    match policy {
        CompressionPolicy::Never => (Compression::None, bytes),
        CompressionPolicy::Always => (Compression::Deflate, deflate(&bytes)),
        CompressionPolicy::Auto => {
            let deflated = deflate(&bytes);
            let saves_a_sector = deflated.len() + SECTOR <= bytes.len();
            let saves_an_eighth = deflated.len() <= bytes.len() - bytes.len() / 8;
            if saves_a_sector && saves_an_eighth {
                (Compression::Deflate, deflated)
            } else {
                (Compression::None, bytes)
            }
        }
    }
}

fn sectors(bytes: usize) -> usize {
    bytes.div_ceil(SECTOR)
}

struct Pending {
    id: AssetId,
    asset_type: AssetType,
    compression: Compression,
    stored: Vec<u8>,
    bytes: usize,
}

/// A package in the making. Entries are laid out in the order they are added.
#[derive(Default)]
pub struct PackageBuilder {
    entries: Vec<Pending>,
    ids: HashSet<AssetId>,
}

impl PackageBuilder {
    pub fn new() -> Self {
        Self::default()
    }

    /// Adds a cooked file (its FileHeader and payload) under `id`.
    pub fn add(
        &mut self,
        id: AssetId,
        asset_type: AssetType,
        cooked: Vec<u8>,
        policy: CompressionPolicy,
    ) -> Result<(), PackError> {
        if cooked.is_empty() {
            return Err(PackError::EmptyEntry(id.value));
        }
        self.add_prepared(id, asset_type, prepare(cooked, policy))
    }

    /// Adds an entry whose storage is already decided (from a cook cache).
    pub fn add_prepared(
        &mut self,
        id: AssetId,
        asset_type: AssetType,
        prepared: Prepared,
    ) -> Result<(), PackError> {
        if prepared.bytes == 0 || prepared.stored.is_empty() {
            return Err(PackError::EmptyEntry(id.value));
        }
        if !self.ids.insert(id) {
            return Err(PackError::DuplicateId(id.value));
        }
        self.entries.push(Pending {
            id,
            asset_type,
            compression: prepared.compression,
            stored: prepared.stored,
            bytes: prepared.bytes,
        });
        Ok(())
    }

    /// The package's bytes.
    pub fn build(self) -> Result<Vec<u8>, PackError> {
        let toc_bytes = self.entries.len() * ENTRY_BYTES;
        let data_sector = sectors(HEADER_BYTES + toc_bytes);

        let mut toc = Vec::with_capacity(self.entries.len());
        let mut sector = data_sector;
        for entry in &self.entries {
            toc.push(PackageEntry {
                id: entry.id,
                offset_sectors: u32::try_from(sector).map_err(|_| PackError::TooLarge)?,
                stored_bytes: u32::try_from(entry.stored.len()).map_err(|_| PackError::TooLarge)?,
                bytes: u32::try_from(entry.bytes).map_err(|_| PackError::TooLarge)?,
                asset_type: entry.asset_type,
                compression: entry.compression,
                reserved: 0,
            });
            sector += sectors(entry.stored.len());
        }
        let total = sector * SECTOR;
        if u32::try_from(total).is_err() {
            return Err(PackError::TooLarge);
        }
        toc.sort_by_key(|entry| entry.id);

        let toc_data: Vec<u8> = toc
            .iter()
            .flat_map(|entry| bytemuck::bytes_of(entry).to_vec())
            .collect();
        let mut header = PackageHeader {
            file: FileHeader::default(),
            entry_count: toc.len() as u32,
            toc_offset: HEADER_BYTES as u32,
            data_sector: data_sector as u32,
            reserved: 0,
        };

        // The FileHeader covers what follows it, as in every cooked file: the rest of the package
        // header, then the TOC.
        let mut out = vec![0u8; total];
        out[..HEADER_BYTES].copy_from_slice(bytemuck::bytes_of(&header));
        out[HEADER_BYTES..HEADER_BYTES + toc_bytes].copy_from_slice(&toc_data);
        header.file = FileHeader::for_payload::<PackageHeader>(
            0,
            &out[FILE_HEADER_BYTES..HEADER_BYTES + toc_bytes],
        );
        out[..HEADER_BYTES].copy_from_slice(bytemuck::bytes_of(&header));
        let mut sector = data_sector;
        for entry in &self.entries {
            let start = sector * SECTOR;
            out[start..start + entry.stored.len()].copy_from_slice(&entry.stored);
            sector += sectors(entry.stored.len());
        }
        Ok(out)
    }
}

/// A checked package.
#[derive(Debug)]
pub struct PackageView<'a> {
    pub header: PackageHeader,
    /// Sorted by id.
    pub entries: Vec<PackageEntry>,
    bytes: &'a [u8],
}

impl PackageView<'_> {
    pub fn find(&self, id: AssetId) -> Option<&PackageEntry> {
        self.entries
            .binary_search_by_key(&id, |entry| entry.id)
            .ok()
            .map(|i| &self.entries[i])
    }

    /// The entry's bytes as stored.
    pub fn stored(&self, entry: &PackageEntry) -> &[u8] {
        let start = entry.offset_sectors as usize * SECTOR;
        &self.bytes[start..start + entry.stored_bytes as usize]
    }

    /// The entry's cooked file, inflated if it was deflated.
    pub fn contents(&self, entry: &PackageEntry) -> Result<Vec<u8>, PackError> {
        let stored = self.stored(entry);
        let bad = |reason: String| PackError::BadEntry {
            id: entry.id.value,
            reason,
        };
        let contents = match entry.compression {
            Compression::None => stored.to_vec(),
            Compression::Deflate => miniz_oxide::inflate::decompress_to_vec(stored)
                .map_err(|error| bad(format!("does not inflate: {error:?}")))?,
        };
        if contents.len() != entry.bytes as usize {
            return Err(bad(format!(
                "inflates to {} bytes, not {}",
                contents.len(),
                entry.bytes
            )));
        }
        Ok(contents)
    }
}

/// Checks `bytes` as a package: the engine's assets::Package refuses what this refuses.
pub fn read_package(bytes: &[u8]) -> Result<PackageView<'_>, PackError> {
    if bytes.len() < HEADER_BYTES {
        return Err(PackError::BadHeader(format!(
            "{} bytes, under a header's {HEADER_BYTES}",
            bytes.len()
        )));
    }
    let header: PackageHeader = bytemuck::checked::try_pod_read_unaligned(&bytes[..HEADER_BYTES])
        .map_err(|error| PackError::BadHeader(format!("{error}")))?;

    let format = PackageHeader::layout()
        .format
        .expect("PackageHeader is a format");
    if header.file.magic != u32::from_le_bytes(format.magic) {
        return Err(PackError::BadHeader(format!(
            "magic {:#010x}, not EPKG",
            header.file.magic
        )));
    }
    if header.file.version != format.version {
        return Err(PackError::BadHeader(format!(
            "version {}, not {}",
            header.file.version, format.version
        )));
    }

    let count = header.entry_count as usize;
    let toc_bytes = count * ENTRY_BYTES;
    if header.toc_offset as usize != HEADER_BYTES {
        return Err(PackError::BadToc(format!(
            "starts at {}, not {HEADER_BYTES}",
            header.toc_offset
        )));
    }
    if header.file.payload_bytes as usize != HEADER_TAIL_BYTES + toc_bytes {
        return Err(PackError::BadToc(format!(
            "{} entries, but the header covers {} bytes",
            count, header.file.payload_bytes
        )));
    }
    if HEADER_BYTES + toc_bytes > bytes.len() {
        return Err(PackError::BadToc(
            "runs past the end of the file".to_string(),
        ));
    }
    let toc_data = &bytes[HEADER_BYTES..HEADER_BYTES + toc_bytes];
    if fnv1a32(&bytes[FILE_HEADER_BYTES..HEADER_BYTES + toc_bytes]) != header.file.payload_hash {
        return Err(PackError::BadToc("its hash does not match".to_string()));
    }
    let first_free = sectors(HEADER_BYTES + toc_bytes);
    if (header.data_sector as usize) < first_free {
        return Err(PackError::BadToc(format!(
            "data starts at sector {}, inside the TOC",
            header.data_sector
        )));
    }

    let mut entries = Vec::with_capacity(count);
    for chunk in toc_data.as_chunks::<ENTRY_BYTES>().0 {
        let entry: PackageEntry = bytemuck::checked::try_pod_read_unaligned(chunk)
            .map_err(|error| PackError::BadToc(format!("an entry does not read: {error}")))?;
        entries.push(entry);
    }

    for pair in entries.windows(2) {
        if pair[0].id >= pair[1].id {
            return Err(PackError::BadToc(format!(
                "not sorted by id at {:#018x}",
                pair[1].id.value
            )));
        }
    }

    let mut ranges = Vec::with_capacity(count);
    for entry in &entries {
        let bad = |reason: &str| PackError::BadEntry {
            id: entry.id.value,
            reason: reason.to_string(),
        };
        if entry.stored_bytes == 0 || entry.bytes == 0 {
            return Err(bad("is empty"));
        }
        if entry.compression == Compression::None && entry.stored_bytes != entry.bytes {
            return Err(bad("is stored raw, but its sizes differ"));
        }
        if entry.reserved != 0 {
            return Err(bad("has reserved bits set"));
        }
        if (entry.offset_sectors) < header.data_sector {
            return Err(bad("starts before the data"));
        }
        let start = entry.offset_sectors as usize * SECTOR;
        let end = start + entry.stored_bytes as usize;
        if end > bytes.len() {
            return Err(bad("runs past the end of the file"));
        }
        ranges.push((start, end, entry.id));
    }
    ranges.sort();
    for pair in ranges.windows(2) {
        if pair[0].1 > pair[1].0 {
            return Err(PackError::BadEntry {
                id: pair[1].2.value,
                reason: "overlaps another entry".to_string(),
            });
        }
    }

    Ok(PackageView {
        header,
        entries,
        bytes,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn id(value: u64) -> AssetId {
        AssetId { value }
    }

    fn compressible(len: usize) -> Vec<u8> {
        (0..len).map(|i| b"ember "[i % 6]).collect()
    }

    /// Bytes deflate cannot shrink (an LCG's high bytes).
    fn incompressible(len: usize) -> Vec<u8> {
        let mut state = 0x1234_5678u32;
        (0..len)
            .map(|_| {
                state = state.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                (state >> 24) as u8
            })
            .collect()
    }

    #[test]
    fn round_trips_entries_in_add_order() {
        let mut builder = PackageBuilder::new();
        builder
            .add(
                id(30),
                AssetType::Json,
                b"{}".to_vec(),
                CompressionPolicy::Auto,
            )
            .unwrap();
        builder
            .add(
                id(10),
                AssetType::Blob,
                compressible(20_000),
                CompressionPolicy::Auto,
            )
            .unwrap();
        builder
            .add(
                id(20),
                AssetType::Blob,
                incompressible(5_000),
                CompressionPolicy::Auto,
            )
            .unwrap();
        let bytes = builder.build().unwrap();
        let view = read_package(&bytes).unwrap();

        assert_eq!(bytes.len() % SECTOR, 0);
        let ids: Vec<u64> = view.entries.iter().map(|e| e.id.value).collect();
        assert_eq!(ids, [10, 20, 30], "the TOC is sorted by id");

        // Laid out in add order: 30, then 10, then 20.
        let (a, b, c) = (
            view.find(id(30)).unwrap(),
            view.find(id(10)).unwrap(),
            view.find(id(20)).unwrap(),
        );
        assert_eq!(a.offset_sectors, view.header.data_sector);
        assert!(a.offset_sectors < b.offset_sectors && b.offset_sectors < c.offset_sectors);

        assert_eq!(
            a.compression,
            Compression::None,
            "too small to save a sector"
        );
        assert_eq!(b.compression, Compression::Deflate);
        assert_eq!(c.compression, Compression::None, "deflate cannot shrink it");
        assert_eq!(view.contents(b).unwrap(), compressible(20_000));
        assert_eq!(view.contents(c).unwrap(), incompressible(5_000));
        assert!(view.find(id(40)).is_none());
    }

    #[test]
    fn honours_never_and_always() {
        let (never, _) = choose_storage(compressible(20_000), CompressionPolicy::Never);
        let (always, stored) = choose_storage(b"tiny".to_vec(), CompressionPolicy::Always);
        assert_eq!(never, Compression::None);
        assert_eq!(always, Compression::Deflate);
        assert_eq!(
            miniz_oxide::inflate::decompress_to_vec(&stored).unwrap(),
            b"tiny"
        );
    }

    #[test]
    fn refuses_duplicates_and_empty_entries() {
        let mut builder = PackageBuilder::new();
        builder
            .add(id(1), AssetType::Blob, vec![1], CompressionPolicy::Never)
            .unwrap();
        assert_eq!(
            builder.add(id(1), AssetType::Blob, vec![2], CompressionPolicy::Never),
            Err(PackError::DuplicateId(1))
        );
        assert_eq!(
            builder.add(id(2), AssetType::Blob, vec![], CompressionPolicy::Never),
            Err(PackError::EmptyEntry(2))
        );
    }

    #[test]
    fn an_empty_package_is_a_header_and_no_entries() {
        let bytes = PackageBuilder::new().build().unwrap();
        assert_eq!(bytes.len(), SECTOR);
        assert!(read_package(&bytes).unwrap().entries.is_empty());
    }

    fn fixture() -> Vec<u8> {
        let mut builder = PackageBuilder::new();
        builder
            .add(
                id(5),
                AssetType::Blob,
                incompressible(3_000),
                CompressionPolicy::Never,
            )
            .unwrap();
        builder
            .add(
                id(7),
                AssetType::Json,
                b"[1]".to_vec(),
                CompressionPolicy::Never,
            )
            .unwrap();
        builder.build().unwrap()
    }

    #[test]
    fn refuses_damaged_packages() {
        let good = fixture();
        let entry = |n: usize| HEADER_BYTES + n * ENTRY_BYTES;
        let damage = |offset: usize, value: u8| {
            let mut bytes = good.clone();
            bytes[offset] = value;
            bytes
        };

        assert!(matches!(
            read_package(&good[..10]),
            Err(PackError::BadHeader(_))
        ));
        assert!(matches!(
            read_package(&damage(0, b'X')),
            Err(PackError::BadHeader(_))
        ));
        assert!(matches!(
            read_package(&damage(4, 3)), // a version this crate does not read
            Err(PackError::BadHeader(_))
        ));
        assert!(matches!(
            read_package(&damage(entry(0) + 8, 0x40)),
            Err(PackError::BadToc(_))
        )); // hash
        assert!(matches!(
            read_package(&good[..SECTOR + 100]),
            Err(PackError::BadEntry { .. })
        ));

        // A consistent TOC whose entry runs past the file: re-hash after the change.
        let mut bytes = good.clone();
        bytes[entry(0) + 13] = 0xFF; // the first entry's stored_bytes and bytes: 3000 -> 65464
        bytes[entry(0) + 17] = 0xFF;
        let hash = fnv1a32(&bytes[FILE_HEADER_BYTES..entry(2)]);
        bytes[12..16].copy_from_slice(&hash.to_le_bytes());
        assert!(matches!(
            read_package(&bytes),
            Err(PackError::BadEntry { .. })
        ));
    }
}
