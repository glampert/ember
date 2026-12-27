// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.rs
// Brief: ember-run command line: runs Ember executables and unit tests.
// ================================================================================================

//! ember-run: runs Ember executables and unit tests, natively or in PCSX2.
//!
//!   ember-run run  build/ps2-debug/bin/hello-triangle.elf   # PCSX2 until you close it (Ctrl+C stops)
//!   ember-run run  build/ps2-debug/bin/hello-triangle.elf -- --frames 300  # stops at the exit line
//!   ember-run run  build/pc-debug/bin/hello-triangle -- --frames 120
//!   ember-run test build/ps2-debug/bin/ember-unit-tests.elf # stops at EMBER_TESTS_DONE
//!   ember-run test build/pc-asan/bin/ember-unit-tests
//!   ember-run run  build/ps2-debug/bin/bump-cube.elf -- --smoketest           # against its references
//!   ember-run run  build/ps2-debug/bin/bump-cube.elf --bless samples/bump-cube/references/ps2
//!
//! `.elf` files run in PCSX2, anything else natively. Arguments after `--` go to the program (in
//! PCSX2 through `-gameargs`, which allows no whitespace inside an argument). A PCSX2 run stops when
//! the engine logs `Goodbye (exit code N)`, or at the end of a crash report, whose call stack it
//! resolves against the ELF (`crash.txt` in the run's folder). Exit status: 0 success, 1 test failure or
//! engine fatal error, 2 tool or environment error.

mod markers;
mod native;
mod packages;
mod pcsx2;
mod references;
mod symbolize;

use anyhow::Result;
use clap::{Args, Parser, Subcommand, ValueEnum};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

#[derive(Parser)]
#[command(
    name = "ember-run",
    version,
    about = "Run Ember executables and unit tests natively or in PCSX2"
)]
struct Cli {
    #[command(subcommand)]
    command: Mode,
}

#[derive(Subcommand)]
enum Mode {
    /// Run a program until it exits (PCSX2: until it logs its exit line, the window is closed or Ctrl+C).
    Run(RunArgs),
    /// Run a unit-test executable and check its `EMBER_TESTS_DONE` summary.
    Test(TestArgs),
}

#[derive(Args)]
struct Common {
    /// The executable. An `.elf` runs in PCSX2 unless --platform says otherwise.
    executable: PathBuf,
    /// Where to run it.
    #[arg(long, value_enum, default_value_t = Platform::Auto)]
    platform: Platform,
    /// PCSX2 executable. Default: $EMBER_PCSX2, else the platform's usual install location.
    #[arg(long)]
    emulator: Option<PathBuf>,
    /// PCSX2 settings file to verify (read-only). Default: the user's PCSX2.ini.
    #[arg(long)]
    pcsx2_config: Option<PathBuf>,
    /// Directory for PCSX2 run directories. Default: <build>/<preset>/runs.
    #[arg(long)]
    runs_dir: Option<PathBuf>,
    /// Print the whole emulator log instead of only the engine's lines.
    #[arg(long)]
    full_log: bool,
    /// PCSX2: copy this file into the run directory before launch, where the program finds it
    /// under `user/` and `host:` (a recording from an earlier run). Repeatable.
    #[arg(long = "stage", value_name = "FILE")]
    stage: Vec<PathBuf>,
    /// Run the program's smoketest blessing new references (adds `--smoketest --bless`), then copy
    /// the ones it wrote under `user/references/<stem>/` into DIR. PC runs get a run directory
    /// (`--user-root`) for it, as PCSX2 runs always do.
    #[arg(long, value_name = "DIR")]
    bless: Option<PathBuf>,
    /// Arguments for the program (after `--`). PCSX2 gets them through `-gameargs`.
    #[arg(last = true)]
    args: Vec<String>,
}

#[derive(Args)]
struct RunArgs {
    #[command(flatten)]
    common: Common,
    /// Stop after this many seconds (default: no limit).
    #[arg(long)]
    timeout: Option<f64>,
}

#[derive(Args)]
struct TestArgs {
    #[command(flatten)]
    common: Common,
    /// Fail if the summary has not appeared after this many seconds.
    #[arg(long, default_value_t = 120.0)]
    timeout: f64,
}

#[derive(Clone, Copy, PartialEq, Eq, ValueEnum)]
enum Platform {
    Auto,
    Pc,
    Pcsx2,
}

impl Platform {
    fn resolve(self, executable: &Path) -> Platform {
        match self {
            // An ELF runs as itself, an ISO image boots as a disc (pcsx2.rs).
            Platform::Auto
                if executable.extension().is_some_and(|e| {
                    e.eq_ignore_ascii_case("elf") || e.eq_ignore_ascii_case("iso")
                }) =>
            {
                Platform::Pcsx2
            }
            Platform::Auto => Platform::Pc,
            other => other,
        }
    }
}

fn main() -> ExitCode {
    let cli = Cli::parse();
    match execute(cli) {
        Ok(true) => ExitCode::SUCCESS,
        Ok(false) => ExitCode::from(1),
        Err(error) => {
            eprintln!("ember-run: error: {error:#}");
            ExitCode::from(2)
        }
    }
}

fn execute(cli: Cli) -> Result<bool> {
    let interrupted = Arc::new(AtomicBool::new(false));
    {
        let flag = Arc::clone(&interrupted);
        // Ctrl+C also reaches the child (same process group); we just stop waiting politely.
        ctrlc::set_handler(move || flag.store(true, Ordering::SeqCst))?;
    }

    let (mut common, test, timeout) = match cli.command {
        Mode::Run(args) => (args.common, false, args.timeout),
        Mode::Test(args) => (args.common, true, Some(args.timeout)),
    };
    if common.bless.is_some() {
        if test {
            anyhow::bail!("--bless is for `run`, not `test`");
        }
        common.args = references::bless_args(&common.args);
    }

    match common.platform.resolve(&common.executable) {
        Platform::Pcsx2 => {
            let options = pcsx2::Options {
                emulator: common.emulator,
                config: common.pcsx2_config,
                runs_dir: common.runs_dir,
                full_log: common.full_log,
                timeout: timeout.map(Duration::from_secs_f64),
                args: common.args,
                stage: common.stage,
                test,
            };
            let outcome = pcsx2::run(&common.executable, &options, interrupted)?;
            report_call_stack(&common.executable, &outcome);
            println!("ember-run: artefacts in {}", outcome.run_dir.display());
            if let Some(destination) = &common.bless {
                let passed = !outcome.fatal && outcome.exit_code == Some(0);
                return finish_bless(&common.executable, &outcome.run_dir, destination, passed);
            }
            if test {
                Ok(report_verdict(
                    outcome.summary,
                    outcome.fatal,
                    outcome.emulator_fault,
                    !outcome.timed_out,
                    outcome
                        .timed_out
                        .then_some(options.timeout.unwrap_or_default()),
                ))
            } else {
                if let Some(code) = outcome.exit_code
                    && code != 0
                {
                    println!("ember-run: the program exited with code {code}");
                }
                Ok(!outcome.fatal && outcome.exit_code.is_none_or(|code| code == 0))
            }
        }
        _ if !common.stage.is_empty() => {
            anyhow::bail!(
                "--stage is for PCSX2 runs; a PC program reads user/ from its own per-user folder"
            )
        }
        _ if test => native::test(&common.executable, &common.args),
        _ if common.bless.is_some() => {
            let run_dir = pcsx2::new_run_dir(&common.executable, common.runs_dir.as_deref())?;
            let mut args = common.args.clone();
            args.push("--user-root".to_string());
            args.push(run_dir.to_string_lossy().into_owned());
            println!(
                "ember-run: {} (run directory: {})",
                common.executable.display(),
                run_dir.display()
            );
            let passed = native::run(&common.executable, &args)? == 0;
            let destination = common.bless.as_deref().unwrap_or(Path::new("."));
            finish_bless(&common.executable, &run_dir, destination, passed)
        }
        _ => Ok(native::run(&common.executable, &common.args)? == 0),
    }
}

/// After a blessing run: copies the references the program wrote into `destination`, if it passed.
fn finish_bless(
    executable: &Path,
    user_root: &Path,
    destination: &Path,
    passed: bool,
) -> Result<bool> {
    if !passed {
        println!("ember-run: the blessing run failed; references left as they were");
        return Ok(false);
    }
    let count = references::bless(executable, user_root, destination)?;
    println!(
        "ember-run: blessed {count} reference(s) into {}",
        destination.display()
    );
    Ok(true)
}

/// Resolves a crash report's frames against the ELF that ran, prints them and keeps them in the
/// run's folder as `crash.txt`. A failure to resolve is a warning: the report itself is in the log.
fn report_call_stack(executable: &Path, outcome: &pcsx2::Outcome) {
    if outcome.frames.is_empty() {
        return;
    }
    let is_elf = executable
        .extension()
        .is_some_and(|e| e.eq_ignore_ascii_case("elf"));
    if !is_elf {
        println!(
            "ember-run: resolve the call stack against the ELF inside the image: \
             mips64r5900el-ps2-elf-addr2line -f -C -i -e build/<preset>/bin/<name>.elf <address>..."
        );
        return;
    }
    match symbolize::symbolize(executable, &outcome.frames) {
        Ok(lines) => {
            println!("ember-run: call stack ({}):", executable.display());
            for line in &lines {
                println!("  {line}");
            }
            let path = outcome.run_dir.join("crash.txt");
            if let Err(error) = std::fs::write(&path, lines.join("\n") + "\n") {
                eprintln!(
                    "ember-run: warning: cannot write {}: {error}",
                    path.display()
                );
            }
        }
        Err(error) => eprintln!("ember-run: warning: cannot resolve the call stack: {error:#}"),
    }
}

/// Prints the verdict of a test run and returns whether it passed. A run passes only with a
/// summary showing at least one test and no failures, no FATAL line, no emulator fault, and a
/// clean process exit; PASS markers alone never make a pass.
pub(crate) fn report_verdict(
    summary: Option<markers::TestSummary>,
    fatal: bool,
    emulator_fault: bool,
    clean_exit: bool,
    timed_out_after: Option<Duration>,
) -> bool {
    let mut problems = Vec::new();
    match summary {
        None => problems.push("no EMBER_TESTS_DONE summary".to_string()),
        Some(s) if s.ok() => {}
        Some(s) if s.failed > 0 => problems.push(format!("{} test(s) failed", s.failed)),
        Some(_) => problems.push("no tests ran".to_string()),
    }
    if fatal {
        problems.push("the engine logged a FATAL error".to_string());
    }
    if emulator_fault {
        problems.push(
            "PCSX2 logged a TLB miss (if it is in _request_end during host: IO it is a known emulator flake: re-run)"
                .to_string(),
        );
    }
    if let Some(limit) = timed_out_after {
        problems.push(format!("timed out after {:.0} s", limit.as_secs_f64()));
    } else if !clean_exit {
        problems.push("the process did not exit cleanly".to_string());
    }

    if problems.is_empty() {
        let s = summary.unwrap_or(markers::TestSummary {
            passed: 0,
            failed: 0,
        });
        println!("ember-run: PASSED ({} tests)", s.passed);
        true
    } else {
        println!("ember-run: FAILED: {}", problems.join("; "));
        false
    }
}
