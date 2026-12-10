// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: symbolize.rs
// Brief: Resolves a crash report's frames against the ELF that ran, with the EE toolchain's addr2line.
// ================================================================================================

//! A PS2 crash report logs raw EE addresses (`#N 0x00123456`, engine/debug/callstack.hpp): the
//! program has no symbols at run time. They resolve against the same build's ELF, which ember-run
//! ran, so it does it for every report. Replaces quake2-ps2's and doom3-bfg-ps2's symbolize.py.

use crate::markers::Frame;
use anyhow::{Context, Result, bail};
use std::path::{Path, PathBuf};
use std::process::Command;

const ADDR2LINE: &str = "mips64r5900el-ps2-elf-addr2line";

/// `$PS2DEV/ee/bin/<addr2line>` if it is there, else the name for a PATH lookup.
fn addr2line() -> PathBuf {
    if let Some(ps2dev) = std::env::var_os("PS2DEV") {
        let path = Path::new(&ps2dev).join("ee").join("bin").join(ADDR2LINE);
        if path.exists() {
            return path;
        }
    }
    PathBuf::from(ADDR2LINE)
}

/// One `function at file:line`; with inlining, the innermost first and then each function it was
/// inlined into.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Location {
    pub function: String,
    pub place: String,
}

/// Runs addr2line once for every frame and returns one line or more per frame, ready to print.
pub fn symbolize(elf: &Path, frames: &[Frame]) -> Result<Vec<String>> {
    let tool = addr2line();
    let output = Command::new(&tool)
        .args(["-a", "-f", "-C", "-i", "-e"])
        .arg(elf)
        .args(frames.iter().map(|f| format!("0x{:08x}", f.address)))
        .output()
        .with_context(|| format!("failed to run {}", tool.display()))?;
    if !output.status.success() {
        bail!(
            "{} failed: {}",
            tool.display(),
            String::from_utf8_lossy(&output.stderr).trim()
        );
    }
    let groups = parse_addr2line(&String::from_utf8_lossy(&output.stdout));
    if groups.len() != frames.len() {
        bail!(
            "{} answered for {} of {} addresses",
            tool.display(),
            groups.len(),
            frames.len()
        );
    }
    Ok(format_frames(frames, &groups))
}

/// addr2line `-a -f -i` output: per address a `0x...` line, then function/place line pairs, the
/// innermost first when inlined.
pub fn parse_addr2line(output: &str) -> Vec<Vec<Location>> {
    let mut groups: Vec<Vec<Location>> = Vec::new();
    let mut lines = output.lines().peekable();
    while let Some(line) = lines.next() {
        if line.starts_with("0x") {
            groups.push(Vec::new());
            continue;
        }
        let Some(group) = groups.last_mut() else {
            continue;
        };
        let place = match lines.peek() {
            Some(next) if !next.starts_with("0x") => lines.next().unwrap_or_default(),
            _ => "??:?",
        };
        group.push(Location {
            function: line.to_string(),
            place: place.to_string(),
        });
    }
    groups
}

pub fn format_frames(frames: &[Frame], groups: &[Vec<Location>]) -> Vec<String> {
    let mut lines = Vec::new();
    for (frame, group) in frames.iter().zip(groups) {
        let mut locations = group.iter();
        let head = match locations.next() {
            Some(location) => format!("{} at {}", location.function, location.place),
            None => "??".to_string(),
        };
        lines.push(format!(
            "#{:<2} 0x{:08x} {head}",
            frame.index, frame.address
        ));
        for location in locations {
            lines.push(format!(
                "               inlined into {} at {}",
                location.function, location.place
            ));
        }
    }
    lines
}

#[cfg(test)]
mod tests {
    use super::*;

    const OUTPUT: &str = "0x001597d8\n\
                          (anonymous namespace)::level_2(std::span<unsigned int, 4294967295u>)\n\
                          /src/ember/engine/tests/unit/debug/callstack_tests.cpp:29\n\
                          0x00159838\n\
                          ember::sys::fs::read_all(char const*)\n\
                          /src/ember/engine/sys/fs/file.cpp:88\n\
                          game_update\n\
                          /src/ember/samples/x/main.cpp:12\n\
                          0x00000010\n\
                          ??\n\
                          ??:0\n";

    #[test]
    fn parses_groups_with_inlining() {
        let groups = parse_addr2line(OUTPUT);
        assert_eq!(groups.len(), 3);
        assert_eq!(groups[0].len(), 1);
        assert_eq!(
            groups[0][0].place,
            "/src/ember/engine/tests/unit/debug/callstack_tests.cpp:29"
        );
        assert_eq!(groups[1].len(), 2);
        assert_eq!(groups[1][1].function, "game_update");
        assert_eq!(groups[2][0].function, "??");
    }

    #[test]
    fn formats_frames() {
        let frames = [
            Frame {
                index: 0,
                address: 0x0015_97d8,
            },
            Frame {
                index: 1,
                address: 0x0015_9838,
            },
        ];
        let groups = parse_addr2line(OUTPUT);
        let lines = format_frames(&frames, &groups[..2]);
        assert_eq!(lines.len(), 3);
        assert!(lines[0].starts_with("#0  0x001597d8 (anonymous namespace)::level_2("));
        assert!(lines[0].ends_with("callstack_tests.cpp:29"));
        assert!(lines[1].contains("read_all(char const*) at /src/ember/engine/sys/fs/file.cpp:88"));
        assert!(lines[2].contains("inlined into game_update at /src/ember/samples/x/main.cpp:12"));
    }

    #[test]
    fn tolerates_a_missing_place() {
        let groups = parse_addr2line("0x00100000\nmain\n0x00100004\n");
        assert_eq!(groups.len(), 2);
        assert_eq!(groups[0][0].place, "??:?");
        assert!(groups[1].is_empty());
    }
}
