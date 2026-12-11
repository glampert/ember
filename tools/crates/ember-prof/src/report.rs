// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: report.rs
// Brief: ember-prof's reports over a parsed frame log: the summary and the per-frame CSV.
//
// Marker times are nested, not additive: a path's time includes its children's (performance.md).
// A path that appears more than once in a frame counts as one sample of their sum.
// ================================================================================================

use crate::eflg::{
    FRAME_FLUSH_STARTED, FRAME_LOADER_BUSY, FRAME_WRITER_BUSY, Frame, Log, marker_paths,
};
use std::collections::BTreeMap;
use std::fmt::Write;

/// Mean, nearest-rank percentiles and the maximum of a set of samples.
#[derive(Debug, Clone, PartialEq)]
pub struct Spread {
    pub count: usize,
    pub mean: f64,
    pub p50: f64,
    pub p95: f64,
    pub max: f64,
}

pub fn spread(samples: &[f64]) -> Option<Spread> {
    if samples.is_empty() {
        return None;
    }
    let mut sorted = samples.to_vec();
    sorted.sort_by(f64::total_cmp);
    let rank = |p: f64| {
        let index = ((p * sorted.len() as f64).ceil() as usize).clamp(1, sorted.len()) - 1;
        sorted[index]
    };
    Some(Spread {
        count: sorted.len(),
        mean: sorted.iter().sum::<f64>() / sorted.len() as f64,
        p50: rank(0.50),
        p95: rank(0.95),
        max: sorted[sorted.len() - 1],
    })
}

/// Each path's microseconds in one frame, in the order the paths first appear.
fn frame_paths(log: &Log, frame: &Frame) -> Vec<(String, f64)> {
    let mut out: Vec<(String, f64)> = Vec::new();
    for (path, marker) in marker_paths(log, frame).into_iter().zip(&frame.markers) {
        let us = log.cycles_to_us(u64::from(marker.end.saturating_sub(marker.begin)));
        match out.iter_mut().find(|(p, _)| *p == path) {
            Some((_, total)) => *total += us,
            None => out.push((path, us)),
        }
    }
    out
}

/// Column order: paths, then counters, each by first appearance in the log.
fn columns(log: &Log) -> (Vec<String>, Vec<u16>) {
    let mut paths: Vec<String> = Vec::new();
    let mut counters: Vec<u16> = Vec::new();
    for frame in &log.frames {
        for (path, _) in frame_paths(log, frame) {
            if !paths.contains(&path) {
                paths.push(path);
            }
        }
        for &(name, _) in &frame.counters {
            if !counters.contains(&name) {
                counters.push(name);
            }
        }
    }
    (paths, counters)
}

/// The costliest chain of a frame: its biggest top-level marker, then that marker's biggest
/// child, and so on down ("update/physics 12.3 ms").
fn costliest_chain(log: &Log, frame: &Frame) -> Option<(String, f64)> {
    let paths = marker_paths(log, frame);
    let mut best: Option<(usize, f64)> = None;
    let mut depth = 0u8;
    let mut parent_path: Option<String> = None;
    loop {
        let mut level_best: Option<(usize, f64)> = None;
        for (i, marker) in frame.markers.iter().enumerate() {
            let under_parent = match &parent_path {
                Some(parent) => paths[i].starts_with(&format!("{parent}/")),
                None => true,
            };
            if marker.depth != depth || !under_parent {
                continue;
            }
            let us = log.cycles_to_us(u64::from(marker.end.saturating_sub(marker.begin)));
            if level_best.is_none_or(|(_, b)| us > b) {
                level_best = Some((i, us));
            }
        }
        match level_best {
            Some((i, us)) => {
                best = Some((i, us));
                parent_path = Some(paths[i].clone());
                depth = depth.saturating_add(1);
            }
            None => break,
        }
    }
    best.map(|(i, us)| (paths[i].clone(), us))
}

pub fn summary(log: &Log, budget_us: f64) -> String {
    let mut out = String::new();
    let platform = match log.header.platform {
        1 => "PS2",
        2 => "PC",
        _ => "unknown platform",
    };
    let _ = writeln!(
        out,
        "{} frames ({}), first frame {}, {} cycles/s",
        log.frames.len(),
        platform,
        log.header.first_frame,
        log.header.cycles_per_second
    );
    match (log.end, log.truncated_at) {
        (Some(frames), _) => {
            let _ = writeln!(out, "complete: End record after {frames} frames");
        }
        (None, Some(at)) => {
            let _ = writeln!(
                out,
                "INCOMPLETE: the file ends inside a record at offset {at} (no End record)"
            );
        }
        (None, None) => {
            let _ = writeln!(out, "INCOMPLETE: no End record");
        }
    }
    if log.lost_bytes > 0 {
        let _ = writeln!(
            out,
            "LOST: {} bytes dropped while the writer was busy",
            log.lost_bytes
        );
    }
    if log.unknown_records > 0 {
        let _ = writeln!(
            out,
            "{} records of unknown types skipped",
            log.unknown_records
        );
    }

    let frame_us: Vec<f64> = log
        .frames
        .iter()
        .map(|f| log.cycles_to_us(u64::from(f.cycles)))
        .collect();
    if let Some(s) = spread(&frame_us) {
        let slowest = log
            .frames
            .iter()
            .max_by_key(|f| f.cycles)
            .map_or(0, |f| f.index);
        let _ = writeln!(
            out,
            "\nframe: mean {:.0} us, p50 {:.0}, p95 {:.0}, max {:.0} (frame {slowest})",
            s.mean, s.p50, s.p95, s.max
        );
    }

    let flags = |bit: u16| log.frames.iter().filter(|f| f.flags & bit != 0).count();
    let _ = writeln!(
        out,
        "frames with a flush started: {}, writer busy at the end: {}, loader busy: {}",
        flags(FRAME_FLUSH_STARTED),
        flags(FRAME_WRITER_BUSY),
        flags(FRAME_LOADER_BUSY)
    );
    let dropped: u64 = log.frames.iter().map(|f| u64::from(f.dropped)).sum();
    if dropped > 0 {
        let _ = writeln!(
            out,
            "profiler markers dropped (frame full or too deep): {dropped}"
        );
    }

    let (paths, counters) = columns(log);
    if !paths.is_empty() {
        let mut samples: BTreeMap<&str, Vec<f64>> = BTreeMap::new();
        for frame in &log.frames {
            for (path, us) in frame_paths(log, frame) {
                if let Some(path) = paths.iter().find(|p| **p == path) {
                    samples.entry(path.as_str()).or_default().push(us);
                }
            }
        }
        let width = paths.iter().map(String::len).max().unwrap_or(0).max(6);
        let _ = writeln!(
            out,
            "\n{:width$}  {:>6}  {:>9}  {:>9}  {:>9}  (us)",
            "marker", "frames", "mean", "p95", "max"
        );
        for path in &paths {
            if let Some(s) = samples.get(path.as_str()).and_then(|v| spread(v)) {
                let _ = writeln!(
                    out,
                    "{path:width$}  {:>6}  {:>9.1}  {:>9.1}  {:>9.1}",
                    s.count, s.mean, s.p95, s.max
                );
            }
        }
    }

    if !counters.is_empty() {
        let _ = writeln!(
            out,
            "\n{:24}  {:>12}  {:>12}  {:>12}",
            "counter", "mean", "min", "max"
        );
        for id in &counters {
            let values: Vec<f64> = log
                .frames
                .iter()
                .flat_map(|f| {
                    f.counters
                        .iter()
                        .filter(|(n, _)| n == id)
                        .map(|&(_, v)| f64::from(v))
                })
                .collect();
            if let Some(s) = spread(&values) {
                let min = values.iter().copied().fold(f64::INFINITY, f64::min);
                let _ = writeln!(
                    out,
                    "{:24}  {:>12.1}  {:>12.0}  {:>12.0}",
                    log.name(*id),
                    s.mean,
                    min,
                    s.max
                );
            }
        }
    }

    let mut over: Vec<&Frame> = log
        .frames
        .iter()
        .filter(|f| log.cycles_to_us(u64::from(f.cycles)) > budget_us)
        .collect();
    let _ = writeln!(out, "\nframes over {budget_us:.0} us: {}", over.len());
    over.sort_by_key(|f| std::cmp::Reverse(f.cycles));
    for frame in over.iter().take(10) {
        let us = log.cycles_to_us(u64::from(frame.cycles));
        match costliest_chain(log, frame) {
            Some((path, path_us)) => {
                let _ = writeln!(
                    out,
                    "  frame {}: {us:.0} us, {path} {path_us:.0} us",
                    frame.index
                );
            }
            None => {
                let _ = writeln!(out, "  frame {}: {us:.0} us", frame.index);
            }
        }
    }

    if !log.notes.is_empty() {
        let _ = writeln!(out, "\nnotes:");
        for note in &log.notes {
            let _ = writeln!(out, "  frame {}: {}", note.frame, note.text);
        }
    }
    out
}

/// One row a frame: index, frame microseconds, each path's microseconds, each counter (empty
/// where a frame has none).
pub fn csv(log: &Log) -> String {
    let (paths, counters) = columns(log);
    let quote = |text: &str| {
        if text.contains([',', '"', '\n']) {
            format!("\"{}\"", text.replace('"', "\"\""))
        } else {
            text.to_string()
        }
    };

    let mut out = String::from("frame,frame_us");
    for path in &paths {
        let _ = write!(out, ",{}", quote(&format!("{path}_us")));
    }
    for id in &counters {
        let _ = write!(out, ",{}", quote(&log.name(*id)));
    }
    out.push('\n');

    for frame in &log.frames {
        let _ = write!(
            out,
            "{},{:.1}",
            frame.index,
            log.cycles_to_us(u64::from(frame.cycles))
        );
        let values = frame_paths(log, frame);
        for path in &paths {
            match values.iter().find(|(p, _)| p == path) {
                Some((_, us)) => {
                    let _ = write!(out, ",{us:.1}");
                }
                None => out.push(','),
            }
        }
        for id in &counters {
            match frame.counters.iter().find(|(n, _)| n == id) {
                Some((_, value)) => {
                    let _ = write!(out, ",{value}");
                }
                None => out.push(','),
            }
        }
        out.push('\n');
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::eflg::parse;
    use crate::eflg::tests::{frame_record, header_1mhz, name_record, record};

    fn sample_log() -> Log {
        let mut bytes = header_1mhz();
        for (id, name) in ["update", "physics", "render", "tris"].iter().enumerate() {
            bytes.extend_from_slice(&name_record(u16::try_from(id).unwrap(), name));
        }
        // One cycle a microsecond. Frame 1 is over a 16 ms budget, mostly in update/physics.
        bytes.extend_from_slice(&frame_record(
            0,
            10_000,
            &[(0, 0, 0, 6_000), (2, 0, 6_000, 9_000)],
            &[(3, 100)],
        ));
        bytes.extend_from_slice(&frame_record(
            1,
            20_000,
            &[
                (0, 0, 0, 15_000),
                (1, 1, 100, 14_000),
                (2, 0, 15_000, 19_000),
            ],
            &[(3, 300)],
        ));
        bytes.extend_from_slice(&frame_record(
            2,
            12_000,
            &[(0, 0, 0, 4_000), (0, 0, 4_000, 5_000)],
            &[],
        ));
        let mut note = 1u32.to_le_bytes().to_vec();
        note.extend_from_slice(b"level loaded");
        bytes.extend_from_slice(&record(3, &note));
        bytes.extend_from_slice(&record(5, &3u32.to_le_bytes()));
        parse(&bytes).unwrap()
    }

    #[test]
    fn spread_uses_nearest_rank() {
        let s = spread(&[5.0, 1.0, 3.0, 2.0, 4.0]).unwrap();
        assert_eq!((s.count, s.p50, s.p95, s.max), (5, 3.0, 5.0, 5.0));
        assert!((s.mean - 3.0).abs() < 1e-9);
        assert!(spread(&[]).is_none());
    }

    #[test]
    fn summary_names_the_slow_frame_and_its_chain() {
        let text = summary(&sample_log(), 16_000.0);
        assert!(
            text.contains("3 frames (PS2)") || text.contains("3 frames (PC)"),
            "{text}"
        );
        assert!(
            text.contains("complete: End record after 3 frames"),
            "{text}"
        );
        assert!(
            text.contains("frame: mean 14000 us, p50 12000, p95 20000, max 20000 (frame 1)"),
            "{text}"
        );
        assert!(text.contains("frames over 16000 us: 1"), "{text}");
        assert!(
            text.contains("frame 1: 20000 us, update/physics 13900 us"),
            "{text}"
        );
        assert!(text.contains("update/physics"), "{text}");
        assert!(text.contains("frame 1: level loaded"), "{text}");
        // tris: mean of 100 and 300, over the frames that have it.
        assert!(text.contains("tris"), "{text}");
        assert!(text.contains("200.0"), "{text}");
    }

    #[test]
    fn csv_has_a_column_per_path_and_counter() {
        let text = csv(&sample_log());
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(
            lines[0],
            "frame,frame_us,update_us,render_us,update/physics_us,tris"
        );
        assert_eq!(lines[1], "0,10000.0,6000.0,3000.0,,100");
        assert_eq!(lines[2], "1,20000.0,15000.0,4000.0,13900.0,300");
        // Two "update" markers in one frame: one sample of their sum.
        assert_eq!(lines[3], "2,12000.0,5000.0,,,");
        assert_eq!(lines.len(), 4);
    }
}
