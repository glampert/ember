// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.rs
// Brief: ember-prof command line: reads the engine's binary frame logs (.eflg, written with
//        --frame-log; engine/profile/frame_log.hpp).
// ================================================================================================

//! ember-prof: reports on a frame log.
//!
//!   ember-prof summary build/ps2-profile/runs/<run>/frames.eflg [--budget-us 16683]
//!   ember-prof csv frames.eflg > frames.csv
//!
//! Marker times are nested, not additive: a parent includes its children.

mod eflg;
mod report;

use anyhow::{Context, Result};
use clap::{Parser, Subcommand};
use std::path::PathBuf;

#[derive(Parser)]
#[command(name = "ember-prof", about = "Reads Ember's binary frame logs (.eflg)")]
struct Cli {
    #[command(subcommand)]
    command: Command,
}

#[derive(Subcommand)]
enum Command {
    /// Frame times, each marker path's and counter's spread, frames over budget, notes.
    Summary {
        file: PathBuf,
        /// The frame budget in microseconds: an NTSC frame at 59.94 Hz by default; 20000 for PAL.
        #[arg(long, default_value_t = 16_683.0)]
        budget_us: f64,
    },
    /// One row a frame: frame time, each marker path's time and each counter, to stdout.
    Csv { file: PathBuf },
}

fn load(file: &PathBuf) -> Result<eflg::Log> {
    let bytes = std::fs::read(file).with_context(|| format!("reading {}", file.display()))?;
    eflg::parse(&bytes).with_context(|| format!("{}", file.display()))
}

fn main() -> Result<()> {
    match Cli::parse().command {
        Command::Summary { file, budget_us } => {
            print!("{}", report::summary(&load(&file)?, budget_us))
        }
        Command::Csv { file } => print!("{}", report::csv(&load(&file)?)),
    }
    Ok(())
}
