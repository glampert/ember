// ================================================================================================
// File: tools/crates/ember-run/src/native.rs
// Brief: Native (PC) runs of samples and unit tests.
// License: MIT OR Apache-2.0
// ================================================================================================

//! Native (PC) runs.

use crate::markers;
use anyhow::{Context, Result};
use std::io::{BufRead, BufReader};
use std::path::Path;
use std::process::{Command, Stdio};

/// Runs a program with inherited stdio and returns its exit code.
pub fn run(executable: &Path, args: &[String]) -> Result<i32> {
    let status = Command::new(executable)
        .args(args)
        .status()
        .with_context(|| format!("failed to start {}", executable.display()))?;
    Ok(status.code().unwrap_or(1))
}

/// Runs a unit-test executable, echoing its output, and checks the summary line.
pub fn test(executable: &Path, args: &[String]) -> Result<bool> {
    let mut child = Command::new(executable)
        .args(args)
        .stdout(Stdio::piped())
        .spawn()
        .with_context(|| format!("failed to start {}", executable.display()))?;

    let mut summary = None;
    let mut fatal = false;
    let stdout = child.stdout.take().context("no stdout pipe")?;
    for line in BufReader::new(stdout).lines() {
        let line = line?;
        println!("{line}");
        fatal |= markers::is_fatal(&line);
        if let Some(found) = markers::parse_summary(&line) {
            summary = Some(found);
        }
    }
    let status = child.wait()?;

    Ok(crate::report_verdict(
        summary,
        fatal,
        false,
        status.success(),
        None,
    ))
}
