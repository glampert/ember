// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.rs
// Brief: ember-lint command line: lints Ember's own C++ for banned APIs.
// ================================================================================================

//! ember-lint: checks Ember's own C++ (engine/, samples/) for banned standard headers,
//! `double`, and #ifdef/defined() on EMBER_* configuration macros.
//!
//!   ember-lint                    # from the repository root: lints engine/ and samples/
//!   ember-lint --root <repo> engine/sys
//!
//! Exit status: 0 clean, 1 findings, 2 error. Output uses GCC's diagnostic format.

mod lexer;
mod rules;

use anyhow::{Context, Result};
use clap::Parser;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

#[derive(Parser)]
#[command(
    name = "ember-lint",
    version,
    about = "Check Ember C++ sources for banned APIs"
)]
struct Cli {
    /// Repository root (default: the current directory).
    #[arg(long, default_value = ".")]
    root: PathBuf,
    /// Files or directories to check, relative to the root (default: engine samples).
    paths: Vec<PathBuf>,
}

const EXTENSIONS: &[&str] = &["h", "hpp", "inl", "cpp", "cc"];

fn main() -> ExitCode {
    match run(Cli::parse()) {
        Ok(0) => ExitCode::SUCCESS,
        Ok(count) => {
            eprintln!("ember-lint: {count} finding(s)");
            ExitCode::from(1)
        }
        Err(error) => {
            eprintln!("ember-lint: error: {error:#}");
            ExitCode::from(2)
        }
    }
}

fn run(cli: Cli) -> Result<usize> {
    let root = cli
        .root
        .canonicalize()
        .with_context(|| format!("root not found: {}", cli.root.display()))?;
    let targets = if cli.paths.is_empty() {
        vec![PathBuf::from("engine"), PathBuf::from("samples")]
    } else {
        cli.paths
    };

    let mut files = Vec::new();
    for target in &targets {
        collect(&root.join(target), &mut files)?;
    }
    files.sort();

    let mut count = 0;
    for file in &files {
        let source =
            fs::read_to_string(file).with_context(|| format!("cannot read {}", file.display()))?;
        let relative = file.strip_prefix(&root).unwrap_or(file);
        let relative = relative.to_string_lossy().replace('\\', "/");
        for finding in rules::check(&rules::FileContext { path: &relative }, &source) {
            println!(
                "{}:{}:{}: error: {} [{}]",
                file.display(),
                finding.line,
                finding.column,
                finding.message,
                finding.rule
            );
            count += 1;
        }
    }
    Ok(count)
}

fn collect(path: &Path, files: &mut Vec<PathBuf>) -> Result<()> {
    if path.is_file() {
        files.push(path.to_path_buf());
        return Ok(());
    }
    let entries =
        fs::read_dir(path).with_context(|| format!("cannot read directory {}", path.display()))?;
    for entry in entries {
        let entry = entry?;
        let entry_path = entry.path();
        if entry.file_type()?.is_dir() {
            collect(&entry_path, files)?;
        } else if entry_path
            .extension()
            .and_then(|e| e.to_str())
            .is_some_and(|e| EXTENSIONS.contains(&e))
        {
            files.push(entry_path);
        }
    }
    Ok(())
}
