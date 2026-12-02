// ================================================================================================
// File: tools/crates/ember-run/src/markers.rs
// Brief: Parses the engine's output contract: test markers, summary, fatal errors.
// License: MIT OR Apache-2.0
// ================================================================================================

//! Parsing of the engine's output contract (engine/test/test.hpp, engine/log.cpp).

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

/// Lines the engine printed (log lines, test markers), as opposed to emulator output.
pub fn is_engine_line(line: &str) -> bool {
    line.contains("[EMBER") || line.contains(SUMMARY_MARKER)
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
    fn classifies_lines() {
        assert!(is_fatal("[EMBER] FATAL core: ASSERT failed: x (a.cpp:1)"));
        assert!(!is_fatal("[EMBER] error core: recoverable"));
        assert!(is_engine_line("[    1.0] [EMBER-TEST] PASS A.B"));
        assert!(!is_engine_line("# Initializing VM"));
        assert!(is_emulator_fault("TLB Miss, pc=0x100 addr=0x10 [load]"));
    }
}
