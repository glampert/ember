// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: markers.rs
// Brief: Parses the engine's output contract: test markers, summary, fatal errors.
// ================================================================================================

/// The runner's final line: `EMBER_TESTS_DONE passed=<n> failed=<n>`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TestSummary {
    pub passed: u32,
    pub failed: u32,
}

impl TestSummary {
    /// A run passes when nothing failed and at least one test ran.
    pub fn ok(self) -> bool {
        self.failed == 0 && self.passed > 0
    }
}

const SUMMARY_MARKER: &str = "EMBER_TESTS_DONE";

/// Finds the summary anywhere in a line (PCSX2 prefixes log lines with a timestamp).
pub fn parse_summary(line: &str) -> Option<TestSummary> {
    let rest = &line[line.find(SUMMARY_MARKER)? + SUMMARY_MARKER.len()..];
    let mut passed = None;
    let mut failed = None;
    for field in rest.split_whitespace() {
        if let Some(value) = field.strip_prefix("passed=") {
            passed = value.parse().ok();
        } else if let Some(value) = field.strip_prefix("failed=") {
            failed = value.parse().ok();
        }
    }
    Some(TestSummary {
        passed: passed?,
        failed: failed?,
    })
}

/// `fatal_error()` and assertion failures log at the FATAL level.
pub fn is_fatal(line: &str) -> bool {
    line.contains("[EMBER] FATAL")
}

/// The last line of every fatal report (engine/debug/crash.hpp): the report is complete.
const CRASH_REPORT_END: &str = "crash report end";

pub fn is_crash_report_end(line: &str) -> bool {
    is_fatal(line) && line.trim_end().ends_with(CRASH_REPORT_END)
}

/// One frame of a crash report's call stack, `[EMBER] FATAL core: #N 0x00123456`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Frame {
    pub index: u32,
    pub address: u32,
}

pub fn parse_frame(line: &str) -> Option<Frame> {
    if !is_fatal(line) {
        return None;
    }
    let rest = line[line.find(": #")? + 3..].trim_end();
    let (index, address) = rest.split_once(' ')?;
    let address = address.trim().strip_prefix("0x")?;
    Some(Frame {
        index: index.parse().ok()?,
        address: u32::from_str_radix(address, 16).ok()?,
    })
}

/// Lines the engine printed (log lines, test markers), as opposed to emulator output.
pub fn is_engine_line(line: &str) -> bool {
    line.contains("[EMBER") || line.contains(SUMMARY_MARKER)
}

const GOODBYE_MARKER: &str = "Goodbye (exit code ";

/// The game loop's last line, `Goodbye (exit code N)` (game.md): the program has ended. In PCSX2
/// the VM keeps running after it, so the runner stops the emulator here.
pub fn parse_goodbye(line: &str) -> Option<i32> {
    if !is_engine_line(line) {
        return None;
    }
    let rest = &line[line.find(GOODBYE_MARKER)? + GOODBYE_MARKER.len()..];
    rest.strip_suffix(')')?.parse().ok()
}

/// PCSX2 reports a bad EE access as a TLB miss. A few of them inside `_request_end` during
/// `host:` IO are a known emulator flake (see .claude/rules/testing.md): re-run before debugging.
pub fn is_emulator_fault(line: &str) -> bool {
    line.contains("TLB Miss")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_summary_with_timestamp_prefix() {
        let summary = parse_summary("[    2.7251] EMBER_TESTS_DONE passed=13 failed=0").unwrap();
        assert_eq!(
            summary,
            TestSummary {
                passed: 13,
                failed: 0
            }
        );
        assert!(summary.ok());
    }

    #[test]
    fn failed_or_empty_runs_are_not_ok() {
        assert!(
            !parse_summary("EMBER_TESTS_DONE passed=12 failed=1")
                .unwrap()
                .ok()
        );
        assert!(
            !parse_summary("EMBER_TESTS_DONE passed=0 failed=0")
                .unwrap()
                .ok()
        );
    }

    #[test]
    fn rejects_incomplete_summaries() {
        assert_eq!(parse_summary("EMBER_TESTS_DONE passed=3"), None);
        assert_eq!(parse_summary("EMBER_TESTS_DONE passed=x failed=0"), None);
        assert_eq!(parse_summary("[EMBER-TEST] PASS A.B"), None);
    }

    #[test]
    fn parses_goodbye() {
        assert_eq!(
            parse_goodbye("[    6.7307] [EMBER] info game: Goodbye (exit code 0)"),
            Some(0)
        );
        assert_eq!(
            parse_goodbye("[EMBER] info game: Goodbye (exit code -3)"),
            Some(-3)
        );
        assert_eq!(parse_goodbye("Goodbye (exit code 0)"), None); // not an engine line
        assert_eq!(
            parse_goodbye("[EMBER] info game: Goodbye (exit code x)"),
            None
        );
        assert_eq!(parse_goodbye("[EMBER] info game: Ran 300 frames"), None);
    }

    #[test]
    fn parses_crash_reports() {
        assert_eq!(
            parse_frame("[    3.1] [EMBER] FATAL core: #12 0x001597d8"),
            Some(Frame {
                index: 12,
                address: 0x0015_97d8
            })
        );
        assert_eq!(parse_frame("[EMBER] info core: #1 0x00100000"), None); // not a FATAL line
        assert_eq!(parse_frame("[EMBER] FATAL core: #x 0x00100000"), None);
        assert_eq!(parse_frame("[EMBER] FATAL core: #1 00100000"), None);
        assert_eq!(
            parse_frame("[EMBER] FATAL core: call stack, innermost first:"),
            None
        );
        assert!(is_crash_report_end(
            "[ 3.2] [EMBER] FATAL core: crash report end"
        ));
        assert!(!is_crash_report_end("[EMBER] info core: crash report end"));
        assert!(!is_crash_report_end(
            "[EMBER] FATAL core: VERIFY failed: x (a.cpp:1)"
        ));
    }

    #[test]
    fn classifies_lines() {
        assert!(is_fatal("[EMBER] FATAL core: ASSERT failed: x (a.cpp:1)"));
        assert!(!is_fatal("[EMBER] error core: recoverable"));
        assert!(is_engine_line("[    1.0] [EMBER-TEST] PASS A.B"));
        assert!(!is_engine_line("# Initializing VM"));
        assert!(is_emulator_fault("TLB Miss, pc=0x100 addr=0x10 [load]"));
    }
}
