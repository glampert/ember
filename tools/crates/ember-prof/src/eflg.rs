// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: eflg.rs
// Brief: The .eflg frame log reader. The format is engine/profile/frame_log.hpp's: a 32-byte
//        header, then records (type u8, reserved u8, payload bytes u16, payload), little-endian.
// ================================================================================================

use anyhow::{Result, bail};
use std::collections::BTreeMap;

pub const MAGIC: &[u8; 4] = b"EFLG";
pub const VERSION: u16 = 1;
pub const HEADER_BYTES: usize = 32;
const RECORD_HEADER_BYTES: usize = 4;
const FRAME_FIXED_BYTES: usize = 16;
const MARKER_BYTES: usize = 12;
const COUNTER_BYTES: usize = 8;
pub const NO_NAME: u16 = 0xFFFF;

const RECORD_NAME: u8 = 1;
const RECORD_FRAME: u8 = 2;
const RECORD_NOTE: u8 = 3;
const RECORD_LOST: u8 = 4;
const RECORD_END: u8 = 5;

pub const FRAME_WRITER_BUSY: u16 = 1 << 0;
pub const FRAME_LOADER_BUSY: u16 = 1 << 1;
pub const FRAME_FLUSH_STARTED: u16 = 1 << 2;

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Header {
    pub platform: u8, // ember::Platform: 1 PS2, 2 PC
    pub cycles_per_second: u32,
    pub first_frame: u32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Marker {
    pub name: u16,
    pub depth: u8,
    pub begin: u32,
    pub end: u32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Frame {
    pub index: u32,
    pub cycles: u32,
    pub dropped: u16,
    pub flags: u16,
    pub markers: Vec<Marker>,
    pub counters: Vec<(u16, u32)>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Note {
    pub frame: u32,
    pub text: String,
}

#[derive(Debug, Default)]
pub struct Log {
    pub header: Header,
    pub names: BTreeMap<u16, String>,
    pub frames: Vec<Frame>,
    pub notes: Vec<Note>,
    pub lost_bytes: u64,
    pub end: Option<u32>,
    pub unknown_records: u32,
    /// Set when the file ends inside a record: the run was cut short, or is still writing.
    pub truncated_at: Option<usize>,
}

impl Log {
    pub fn name(&self, id: u16) -> String {
        match self.names.get(&id) {
            Some(name) => name.clone(),
            None if id == NO_NAME => "(names full)".to_string(),
            None => format!("#{id}"),
        }
    }

    pub fn cycles_to_us(&self, cycles: u64) -> f64 {
        let rate = f64::from(self.header.cycles_per_second.max(1));
        cycles as f64 * 1_000_000.0 / rate
    }
}

fn u16_at(bytes: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([bytes[at], bytes[at + 1]])
}

fn u32_at(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]])
}

fn u64_at(bytes: &[u8], at: usize) -> u64 {
    u64::from(u32_at(bytes, at)) | (u64::from(u32_at(bytes, at + 4)) << 32)
}

/// Parses a whole file. A bad header is an error; a file that ends inside a record is not (the
/// capture was cut short): `truncated_at` says where.
pub fn parse(bytes: &[u8]) -> Result<Log> {
    if bytes.len() < HEADER_BYTES {
        bail!(
            "{} bytes: shorter than the {HEADER_BYTES}-byte header",
            bytes.len()
        );
    }
    if &bytes[0..4] != MAGIC {
        bail!(
            "not a frame log: magic {:02x?}, expected \"EFLG\"",
            &bytes[0..4]
        );
    }
    let version = u16_at(bytes, 4);
    if version != VERSION {
        bail!("frame log version {version}; this ember-prof reads version {VERSION}");
    }

    let mut log = Log {
        header: Header {
            platform: bytes[8],
            cycles_per_second: u32_at(bytes, 12),
            first_frame: u32_at(bytes, 16),
        },
        ..Log::default()
    };

    let mut at = HEADER_BYTES;
    while at < bytes.len() {
        if at + RECORD_HEADER_BYTES > bytes.len() {
            log.truncated_at = Some(at);
            break;
        }
        let kind = bytes[at];
        let payload_len = usize::from(u16_at(bytes, at + 2));
        let start = at + RECORD_HEADER_BYTES;
        let Some(end) = start
            .checked_add(payload_len)
            .filter(|&end| end <= bytes.len())
        else {
            log.truncated_at = Some(at);
            break;
        };
        let payload = &bytes[start..end];

        match kind {
            RECORD_NAME => {
                if payload.len() < 3 || payload.len() != 3 + usize::from(payload[2]) {
                    bail!(
                        "Name record at offset {at}: {} bytes do not match its length byte",
                        payload.len()
                    );
                }
                let text = String::from_utf8_lossy(&payload[3..]).into_owned();
                log.names.insert(u16_at(payload, 0), text);
            }
            RECORD_FRAME => log.frames.push(parse_frame(payload, at)?),
            RECORD_NOTE => {
                if payload.len() < 4 {
                    bail!(
                        "Note record at offset {at}: {} bytes, fewer than its frame number",
                        payload.len()
                    );
                }
                log.notes.push(Note {
                    frame: u32_at(payload, 0),
                    text: String::from_utf8_lossy(&payload[4..]).into_owned(),
                });
            }
            RECORD_LOST => {
                if payload.len() != 8 {
                    bail!(
                        "Lost record at offset {at}: {} bytes, expected 8",
                        payload.len()
                    );
                }
                log.lost_bytes += u64_at(payload, 0);
            }
            RECORD_END => {
                if payload.len() != 4 {
                    bail!(
                        "End record at offset {at}: {} bytes, expected 4",
                        payload.len()
                    );
                }
                log.end = Some(u32_at(payload, 0));
            }
            _ => log.unknown_records += 1,
        }
        at = end;
    }

    Ok(log)
}

fn parse_frame(payload: &[u8], at: usize) -> Result<Frame> {
    if payload.len() < FRAME_FIXED_BYTES {
        bail!(
            "Frame record at offset {at}: {} bytes, fewer than its fixed part",
            payload.len()
        );
    }
    let marker_count = usize::from(u16_at(payload, 10));
    let counter_count = usize::from(u16_at(payload, 12));
    let expected = FRAME_FIXED_BYTES + marker_count * MARKER_BYTES + counter_count * COUNTER_BYTES;
    if payload.len() != expected {
        bail!(
            "Frame record at offset {at}: {} bytes, but {marker_count} markers and {counter_count} counters need {expected}",
            payload.len()
        );
    }

    let markers = (0..marker_count)
        .map(|i| {
            let m = FRAME_FIXED_BYTES + i * MARKER_BYTES;
            Marker {
                name: u16_at(payload, m),
                depth: payload[m + 2],
                begin: u32_at(payload, m + 4),
                end: u32_at(payload, m + 8),
            }
        })
        .collect();
    let counters_at = FRAME_FIXED_BYTES + marker_count * MARKER_BYTES;
    let counters = (0..counter_count)
        .map(|i| {
            let c = counters_at + i * COUNTER_BYTES;
            (u16_at(payload, c), u32_at(payload, c + 4))
        })
        .collect();

    Ok(Frame {
        index: u32_at(payload, 0),
        cycles: u32_at(payload, 4),
        dropped: u16_at(payload, 8),
        flags: u16_at(payload, 14),
        markers,
        counters,
    })
}

/// Each marker's path ("update/physics") from the depths: markers come in the order they began,
/// so a marker's parent is the last one seen one level up.
pub fn marker_paths(log: &Log, frame: &Frame) -> Vec<String> {
    let mut stack: Vec<String> = Vec::new();
    frame
        .markers
        .iter()
        .map(|marker| {
            let depth = usize::from(marker.depth);
            stack.truncate(depth);
            let name = log.name(marker.name);
            let path = match stack.last() {
                Some(parent) => format!("{parent}/{name}"),
                None => name,
            };
            stack.push(path.clone());
            path
        })
        .collect()
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// engine/tests/unit/profile/frame_log_tests.cpp's kGolden: the C++ encoder writes exactly
    /// these bytes. Change both together, with the format version.
    #[rustfmt::skip]
    pub(crate) const GOLDEN: &[u8] = &[
        // Header: "EFLG", version 1, flags 0, Pc, reserved, 1000 cycles a second, first frame 7.
        0x45, 0x46, 0x4C, 0x47, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0xE8, 0x03, 0x00, 0x00,
        0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        // Name 0 "update", Name 1 "n".
        0x01, 0x00, 0x09, 0x00, 0x00, 0x00, 0x06, b'u', b'p', b'd', b'a', b't', b'e',
        0x01, 0x00, 0x04, 0x00, 0x01, 0x00, 0x01, b'n',
        // Frame 7: 500 cycles, no drops, one marker, one counter, flags 4.
        0x02, 0x00, 0x24, 0x00, 0x07, 0x00, 0x00, 0x00, 0xF4, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
        0x01, 0x00, 0x04, 0x00,
        // Marker: name 0, depth 0, 10..20. Counter: name 1, 42.
        0x00, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00,
        0x01, 0x00, 0x00, 0x00, 0x2A, 0x00, 0x00, 0x00,
        // Note at frame 8 "hi", Lost 300 bytes, End after 1 frame.
        0x03, 0x00, 0x06, 0x00, 0x08, 0x00, 0x00, 0x00, b'h', b'i',
        0x04, 0x00, 0x08, 0x00, 0x2C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x05, 0x00, 0x04, 0x00, 0x01, 0x00, 0x00, 0x00,
    ];

    /// A record for hand-built logs.
    pub(crate) fn record(kind: u8, payload: &[u8]) -> Vec<u8> {
        let mut out = vec![kind, 0];
        out.extend_from_slice(&u16::try_from(payload.len()).unwrap().to_le_bytes());
        out.extend_from_slice(payload);
        out
    }

    pub(crate) fn name_record(id: u16, name: &str) -> Vec<u8> {
        let mut payload = id.to_le_bytes().to_vec();
        payload.push(u8::try_from(name.len()).unwrap());
        payload.extend_from_slice(name.as_bytes());
        record(RECORD_NAME, &payload)
    }

    /// markers: (name, depth, begin, end)
    pub(crate) fn frame_record(
        index: u32,
        cycles: u32,
        markers: &[(u16, u8, u32, u32)],
        counters: &[(u16, u32)],
    ) -> Vec<u8> {
        let mut payload = Vec::new();
        payload.extend_from_slice(&index.to_le_bytes());
        payload.extend_from_slice(&cycles.to_le_bytes());
        payload.extend_from_slice(&0u16.to_le_bytes());
        payload.extend_from_slice(&u16::try_from(markers.len()).unwrap().to_le_bytes());
        payload.extend_from_slice(&u16::try_from(counters.len()).unwrap().to_le_bytes());
        payload.extend_from_slice(&0u16.to_le_bytes());
        for &(name, depth, begin, end) in markers {
            payload.extend_from_slice(&name.to_le_bytes());
            payload.push(depth);
            payload.push(0);
            payload.extend_from_slice(&begin.to_le_bytes());
            payload.extend_from_slice(&end.to_le_bytes());
        }
        for &(name, value) in counters {
            payload.extend_from_slice(&name.to_le_bytes());
            payload.extend_from_slice(&0u16.to_le_bytes());
            payload.extend_from_slice(&value.to_le_bytes());
        }
        record(RECORD_FRAME, &payload)
    }

    /// A header for 1 MHz cycles (one cycle a microsecond), first frame 0.
    pub(crate) fn header_1mhz() -> Vec<u8> {
        let mut out = GOLDEN[..HEADER_BYTES].to_vec();
        out[12..16].copy_from_slice(&1_000_000u32.to_le_bytes());
        out[16..20].copy_from_slice(&0u32.to_le_bytes());
        out
    }

    #[test]
    fn golden_bytes_from_the_engine() {
        let log = parse(GOLDEN).unwrap();
        assert_eq!(
            log.header,
            Header {
                platform: 2,
                cycles_per_second: 1000,
                first_frame: 7
            }
        );
        assert_eq!(log.name(0), "update");
        assert_eq!(log.name(1), "n");
        assert_eq!(log.frames.len(), 1);
        let frame = &log.frames[0];
        assert_eq!(
            (frame.index, frame.cycles, frame.flags),
            (7, 500, FRAME_FLUSH_STARTED)
        );
        assert_eq!(
            frame.markers,
            vec![Marker {
                name: 0,
                depth: 0,
                begin: 10,
                end: 20
            }]
        );
        assert_eq!(frame.counters, vec![(1, 42)]);
        assert_eq!(
            log.notes,
            vec![Note {
                frame: 8,
                text: "hi".into()
            }]
        );
        assert_eq!(log.lost_bytes, 300);
        assert_eq!(log.end, Some(1));
        assert_eq!(log.truncated_at, None);
        assert!((log.cycles_to_us(500) - 500_000.0).abs() < 1e-6);
    }

    #[test]
    fn engine_fixture_from_a_pc_run() {
        // hello-triangle --frame-log user/frames.eflg --frames 120, on PC (pc-debug).
        let path = concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/short.eflg");
        let bytes = std::fs::read(path).unwrap();
        let log = parse(&bytes).unwrap();
        assert_eq!(log.header.platform, 2);
        assert_eq!(log.frames.len(), 120);
        assert_eq!(log.end, Some(120));
        assert_eq!(log.truncated_at, None);
        let names: Vec<&str> = log.names.values().map(String::as_str).collect();
        assert_eq!(names, ["update", "render", "present"]);
        for (i, frame) in log.frames.iter().enumerate() {
            assert_eq!(frame.index as usize, i);
            assert_eq!(frame.markers.len(), 3);
            assert!(
                frame
                    .markers
                    .iter()
                    .all(|m| m.end >= m.begin && m.end <= frame.cycles)
            );
        }
    }

    #[test]
    fn a_cut_short_file_is_reported_not_refused() {
        let cut = &GOLDEN[..GOLDEN.len() - 3]; // inside the End record
        let log = parse(cut).unwrap();
        assert_eq!(log.frames.len(), 1);
        assert_eq!(log.end, None);
        assert_eq!(log.truncated_at, Some(GOLDEN.len() - 8));

        // A record whose payload runs past the end of the file.
        let mut long = GOLDEN[..HEADER_BYTES].to_vec();
        long.extend_from_slice(&[RECORD_NOTE, 0, 0xFF, 0x00, 1, 2, 3]);
        let log = parse(&long).unwrap();
        assert_eq!(log.truncated_at, Some(HEADER_BYTES));
        assert!(log.notes.is_empty());
    }

    #[test]
    fn bad_headers_are_errors() {
        assert!(
            parse(&GOLDEN[..20])
                .unwrap_err()
                .to_string()
                .contains("shorter than")
        );

        let mut magic = GOLDEN.to_vec();
        magic[0] = b'X';
        assert!(
            parse(&magic)
                .unwrap_err()
                .to_string()
                .contains("not a frame log")
        );

        let mut version = GOLDEN.to_vec();
        version[4] = 2;
        assert!(
            parse(&version)
                .unwrap_err()
                .to_string()
                .contains("version 2")
        );
    }

    #[test]
    fn inconsistent_records_name_their_offset() {
        let mut bytes = header_1mhz();
        let mut frame = frame_record(0, 10, &[(0, 0, 0, 5)], &[]);
        frame[10 + RECORD_HEADER_BYTES] = 2; // claims two markers, holds one
        bytes.extend_from_slice(&frame);
        let error = parse(&bytes).unwrap_err().to_string();
        assert!(error.contains("offset 32"), "{error}");
    }

    #[test]
    fn unknown_records_are_skipped() {
        let mut bytes = header_1mhz();
        bytes.extend_from_slice(&record(99, &[1, 2, 3]));
        bytes.extend_from_slice(&record(RECORD_END, &0u32.to_le_bytes()));
        let log = parse(&bytes).unwrap();
        assert_eq!(log.unknown_records, 1);
        assert_eq!(log.end, Some(0));
    }

    #[test]
    fn paths_follow_depths() {
        let mut bytes = header_1mhz();
        for (id, name) in ["update", "physics", "broad", "render"].iter().enumerate() {
            bytes.extend_from_slice(&name_record(u16::try_from(id).unwrap(), name));
        }
        bytes.extend_from_slice(&frame_record(
            0,
            100,
            &[(0, 0, 0, 50), (1, 1, 5, 40), (2, 2, 6, 10), (3, 0, 50, 90)],
            &[],
        ));
        let log = parse(&bytes).unwrap();
        assert_eq!(
            marker_paths(&log, &log.frames[0]),
            ["update", "update/physics", "update/physics/broad", "render"]
        );
    }
}
