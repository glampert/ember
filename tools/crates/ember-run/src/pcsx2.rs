// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pcsx2.rs
// Brief: PCSX2 runs: launch, log tailing, verdict and a clean stop.
// ================================================================================================

//! PCSX2 runs: an ELF, or an ISO image booted as a disc (scripts/make_iso.py).
//! Rules (.claude/rules/testing.md): never modify the user's emulator settings (they are only
//! read, to check HostFs and console logging are on); never touch a PCSX2 session this tool did
//! not start; stop our own session with SIGINT; one emulator run at a time.

use crate::markers;
use anyhow::{Context, Result, bail};
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

pub struct Options {
    pub emulator: Option<PathBuf>,
    pub config: Option<PathBuf>,
    pub runs_dir: Option<PathBuf>,
    pub full_log: bool,
    pub timeout: Option<Duration>,
    /// Arguments for the ELF, passed with PCSX2's `-gameargs`.
    pub args: Vec<String>,
    /// Files copied into the run directory before launch (`user/` and `host:` there).
    pub stage: Vec<PathBuf>,
    /// Test mode: stop at the summary line (or a FATAL report) and judge the run.
    pub test: bool,
}

/// What a finished session saw.
pub struct Outcome {
    pub summary: Option<markers::TestSummary>,
    pub fatal: bool,
    /// The frames of the crash report's call stack, in the log's order.
    pub frames: Vec<markers::Frame>,
    pub emulator_fault: bool,
    pub timed_out: bool,
    /// The exit code from the engine's `Goodbye (exit code N)` line, if the program ended.
    pub exit_code: Option<i32>,
    pub run_dir: PathBuf,
}

pub fn run(executable: &Path, options: &Options, interrupted: Arc<AtomicBool>) -> Result<Outcome> {
    let emulator = match &options.emulator {
        Some(path) => path.clone(),
        None => default_emulator().context(
            "PCSX2 not found: pass --emulator <path> or set the EMBER_PCSX2 environment variable",
        )?,
    };
    if !emulator.exists() {
        bail!("PCSX2 not found at {}", emulator.display());
    }
    if let Some(name) = running_emulator()? {
        bail!(
            "another PCSX2 session is already running ({name}); close it first (ember-run never touches a session it did not start)"
        );
    }
    match options.config.clone().or_else(default_config) {
        Some(config) if config.exists() => check_config(&config)?,
        Some(config) => eprintln!(
            "ember-run: warning: PCSX2 settings not found at {}; cannot verify HostFs/logging",
            config.display()
        ),
        None => eprintln!(
            "ember-run: warning: unknown PCSX2 settings location; cannot verify HostFs/logging"
        ),
    }

    let game_args = game_args(&disc_boot_args(executable, &options.args))?;
    let staged_names = staged_names(&options.stage)?;
    let run_dir = stage(executable, options.runs_dir.as_deref())?;
    for (source, name) in options.stage.iter().zip(&staged_names) {
        fs::copy(source, run_dir.join(name))
            .with_context(|| format!("cannot stage {}", source.display()))?;
        println!("ember-run: staged {}", source.display());
    }
    // A smoketest's references (data/references/<stem>/ is the run folder's in PCSX2).
    let references = crate::references::stage(executable, &run_dir)?;
    if references > 0 {
        println!("ember-run: staged {references} smoketest reference(s)");
    }
    // The program's asset packages (data/packages/<stem>/ is the run folder's in PCSX2).
    let packages = crate::packages::stage(executable, &run_dir)?;
    if packages > 0 {
        println!("ember-run: staged {packages} package(s)");
    }
    let staged = run_dir.join(executable.file_name().context("path has no file name")?);
    let log_path = run_dir.join("emulog.txt");
    let stdout_log = File::create(run_dir.join("stdout.txt"))?;

    println!(
        "ember-run: {} in PCSX2{} (run directory: {})",
        executable.display(),
        if is_disc_image(executable) {
            " as a disc"
        } else {
            ""
        },
        run_dir.display()
    );
    let mut command = Command::new(&emulator);
    command.args(launch_args(&staged, &log_path, game_args.as_deref()));
    let mut child = command
        .current_dir(&run_dir)
        .stdin(Stdio::null())
        .stdout(Stdio::from(stdout_log.try_clone()?))
        .stderr(Stdio::from(stdout_log))
        .spawn()
        .with_context(|| format!("failed to start {}", emulator.display()))?;

    let mut outcome = Outcome {
        summary: None,
        fatal: false,
        frames: Vec::new(),
        emulator_fault: false,
        timed_out: false,
        exit_code: None,
        run_dir: run_dir.clone(),
    };
    let mut tail = LogTail::new(log_path);
    let started = Instant::now();
    let mut stop_requested_at: Option<Instant> = None;
    let mut report = ReportWait::default();

    loop {
        for line in tail.read_lines() {
            observe(&line, options.full_log, &mut outcome);
            report.observe(&line);
        }
        if child.try_wait()?.is_some() {
            break;
        }
        // A test run ends at its summary; any run ends at a complete FATAL report or when the
        // program says goodbye (PCSX2 -batch would otherwise idle for 30-90 s before quitting).
        let done = report.complete()
            || outcome.exit_code.is_some()
            || (options.test && outcome.summary.is_some());
        let timed_out = options
            .timeout
            .is_some_and(|limit| started.elapsed() >= limit);
        if timed_out && stop_requested_at.is_none() {
            outcome.timed_out = true;
        }
        if (done || timed_out || interrupted.load(Ordering::SeqCst)) && stop_requested_at.is_none()
        {
            // Give PCSX2 a moment to flush the last log lines, then ask it to shut down.
            thread::sleep(Duration::from_millis(300));
            request_stop(&child);
            stop_requested_at = Some(Instant::now());
        }
        if let Some(asked) = stop_requested_at
            && asked.elapsed() > Duration::from_secs(8)
        {
            eprintln!("ember-run: PCSX2 did not shut down after SIGINT; killing our session");
            child.kill().ok();
            child.wait().ok();
            break;
        }
        thread::sleep(Duration::from_millis(100));
    }
    for line in tail.read_lines() {
        observe(&line, options.full_log, &mut outcome);
    }
    Ok(outcome)
}

/// A fatal report runs over several FATAL lines (the message, the registers, the call stack) and
/// ends with `crash report end` (engine/debug/crash.hpp). The run stops at that line, or after
/// QUIET_AFTER_FATAL without another FATAL line, for a build or path that never sends it.
#[derive(Default)]
struct ReportWait {
    last_fatal: Option<Instant>,
    ended: bool,
}

const QUIET_AFTER_FATAL: Duration = Duration::from_secs(3);

impl ReportWait {
    fn observe(&mut self, line: &str) {
        if markers::is_fatal(line) {
            self.last_fatal = Some(Instant::now());
            self.ended |= markers::is_crash_report_end(line);
        }
    }

    fn complete(&self) -> bool {
        self.ended
            || self
                .last_fatal
                .is_some_and(|at| at.elapsed() >= QUIET_AFTER_FATAL)
    }
}

fn observe(line: &str, full_log: bool, outcome: &mut Outcome) {
    if full_log || markers::is_engine_line(line) || markers::is_emulator_fault(line) {
        println!("{line}");
    }
    outcome.fatal |= markers::is_fatal(line);
    if let Some(frame) = markers::parse_frame(line) {
        outcome.frames.push(frame);
    }
    outcome.emulator_fault |= markers::is_emulator_fault(line);
    if let Some(summary) = markers::parse_summary(line) {
        outcome.summary = Some(summary);
    }
    if let Some(code) = markers::parse_goodbye(line) {
        outcome.exit_code = Some(code);
    }
}

/// With `-gameargs` PCSX2 passes no program name, so a disc-booted ELF loses its `cdrom0:` launch
/// path and would boot as HostFs (`host:` answers under PCSX2): an ISO run with arguments names
/// the disc profile itself, unless the arguments already pick one.
fn disc_boot_args(executable: &Path, args: &[String]) -> Vec<String> {
    let mut all = Vec::with_capacity(args.len() + 2);
    if is_disc_image(executable) && !args.is_empty() && !args.iter().any(|a| a == "--boot-profile")
    {
        all.push("--boot-profile".to_string());
        all.push("disc".to_string());
    }
    all.extend_from_slice(args);
    all
}

fn is_disc_image(path: &Path) -> bool {
    path.extension()
        .is_some_and(|e| e.eq_ignore_ascii_case("iso"))
}

/// PCSX2's arguments. An ELF runs with `-elf`. An ISO boots as a disc through its SYSTEM.CNF, as
/// a console would (`-fastboot` skips the BIOS intro; the image is the boot file after `--`), and
/// PCSX2 points `host:` at the image's folder.
fn launch_args(staged: &Path, log_path: &Path, game_args: Option<&str>) -> Vec<std::ffi::OsString> {
    let mut args: Vec<std::ffi::OsString> = vec!["-batch".into()];
    if !is_disc_image(staged) {
        args.push("-elf".into());
        args.push(staged.into());
    } else {
        args.push("-fastboot".into());
    }
    args.push("-logfile".into());
    args.push(log_path.into());
    if let Some(game_args) = game_args {
        args.push("-gameargs".into());
        args.push(game_args.into());
    }
    if is_disc_image(staged) {
        args.push("--".into());
        args.push(staged.into());
    }
    args
}

/// The `-gameargs` string for the ELF's arguments, or None without arguments. PCSX2 splits the
/// string at spaces and passes no program name, so the ELF's argv[0] is the first argument (the
/// engine's parser scans from argv[0]). An argument PCSX2 would split or drop is an error.
fn game_args(args: &[String]) -> Result<Option<String>> {
    if args.is_empty() {
        return Ok(None);
    }
    if let Some(bad) = args
        .iter()
        .find(|a| a.is_empty() || a.contains(char::is_whitespace) || a.contains('"'))
    {
        bail!(
            "PCSX2 passes ELF arguments as one space-separated string: {bad:?} cannot be passed (no empty arguments, whitespace or quotes)"
        );
    }
    Ok(Some(args.join(" ")))
}

/// The names staged files take in the run directory: their own, which must be unique.
fn staged_names(files: &[PathBuf]) -> Result<Vec<std::ffi::OsString>> {
    let mut names: Vec<std::ffi::OsString> = Vec::with_capacity(files.len());
    for file in files {
        let name = file
            .file_name()
            .with_context(|| format!("--stage {}: not a file", file.display()))?
            .to_os_string();
        if names.contains(&name) {
            bail!("--stage: two files named {}", name.to_string_lossy());
        }
        names.push(name);
    }
    Ok(names)
}

/// Copies the ELF or ISO into a fresh run directory: `host:` maps to its directory, and the
/// emulator log for this run lives next to it. (On APFS the copy of an image is a clone.)
fn stage(elf: &Path, runs_dir: Option<&Path>) -> Result<PathBuf> {
    let run_dir = new_run_dir(elf, runs_dir)?;
    let elf = elf.canonicalize()?;
    fs::copy(&elf, run_dir.join(elf.file_name().context("no file name")?))?;
    Ok(run_dir)
}

/// A fresh, empty run directory for an executable: `<runs>/<stem>-<milliseconds>/`, where `<runs>`
/// is `--runs-dir`, else `build/<preset>/runs/` beside `bin/` (`build/runs/` for a disc image).
pub fn new_run_dir(elf: &Path, runs_dir: Option<&Path>) -> Result<PathBuf> {
    let elf = elf
        .canonicalize()
        .with_context(|| format!("not found: {}", elf.display()))?;
    let runs_dir = match runs_dir {
        Some(dir) => dir.to_path_buf(),
        // build/ember-disc.iso -> build/runs/
        None if is_disc_image(&elf) => elf
            .parent()
            .context("cannot derive a runs directory; pass --runs-dir")?
            .join("runs"),
        // build/<preset>/bin/x.elf -> build/<preset>/runs/
        None => elf
            .parent()
            .and_then(Path::parent)
            .context("cannot derive a runs directory; pass --runs-dir")?
            .join("runs"),
    };
    let stem = elf.file_stem().and_then(|s| s.to_str()).unwrap_or("run");
    let stamp = SystemTime::now().duration_since(UNIX_EPOCH)?.as_millis();
    let run_dir = runs_dir.join(format!("{stem}-{stamp}"));
    fs::create_dir_all(&run_dir)?;
    Ok(run_dir)
}

#[cfg(unix)]
fn request_stop(child: &Child) {
    // PCSX2 handles SIGINT by shutting the VM down normally. Only our own child is signalled.
    let _ = Command::new("kill")
        .arg("-INT")
        .arg(child.id().to_string())
        .status();
}

#[cfg(not(unix))]
fn request_stop(child: &Child) {
    let _ = Command::new("taskkill")
        .args(["/PID", &child.id().to_string()])
        .status();
}

/// Reads complete lines appended to a growing file.
struct LogTail {
    path: PathBuf,
    offset: u64,
    partial: String,
}

impl LogTail {
    fn new(path: PathBuf) -> Self {
        Self {
            path,
            offset: 0,
            partial: String::new(),
        }
    }

    fn read_lines(&mut self) -> Vec<String> {
        let Ok(mut file) = File::open(&self.path) else {
            return Vec::new();
        };
        if file.seek(SeekFrom::Start(self.offset)).is_err() {
            return Vec::new();
        }
        let mut bytes = Vec::new();
        if file.read_to_end(&mut bytes).is_err() {
            return Vec::new();
        }
        self.offset += bytes.len() as u64;
        self.partial.push_str(&String::from_utf8_lossy(&bytes));
        let mut lines = Vec::new();
        while let Some(end) = self.partial.find('\n') {
            let line: String = self.partial.drain(..=end).collect();
            lines.push(line.trim_end_matches(['\r', '\n']).to_string());
        }
        lines
    }
}

fn default_emulator() -> Option<PathBuf> {
    if let Some(path) = std::env::var_os("EMBER_PCSX2") {
        return Some(PathBuf::from(path));
    }
    if cfg!(target_os = "macos") {
        return Some(PathBuf::from(
            "/Applications/PCSX2.app/Contents/MacOS/PCSX2",
        ));
    }
    let path = std::env::var_os("PATH")?;
    for dir in std::env::split_paths(&path) {
        for name in ["pcsx2-qt", "pcsx2", "pcsx2-qt.exe"] {
            let candidate = dir.join(name);
            if candidate.is_file() {
                return Some(candidate);
            }
        }
    }
    None
}

fn default_config() -> Option<PathBuf> {
    let home = std::env::var_os("HOME").or_else(|| std::env::var_os("USERPROFILE"))?;
    let home = PathBuf::from(home);
    Some(if cfg!(target_os = "macos") {
        home.join("Library/Application Support/PCSX2/inis/PCSX2.ini")
    } else if cfg!(windows) {
        home.join("Documents/PCSX2/inis/PCSX2.ini")
    } else {
        home.join(".config/PCSX2/inis/PCSX2.ini")
    })
}

/// Read-only check of the settings Ember runs need. Never edits the file.
fn check_config(path: &Path) -> Result<()> {
    let text =
        fs::read_to_string(path).with_context(|| format!("cannot read {}", path.display()))?;
    let required = [
        ("EmuCore", "HostFs"),
        ("Logging", "EnableIOPConsole"),
        ("Logging", "EnableFileLogging"),
    ];
    let mut missing = Vec::new();
    for (section, key) in required {
        if ini_value(&text, section, key).as_deref() != Some("true") {
            missing.push(format!("[{section}] {key}"));
        }
    }
    if !missing.is_empty() {
        bail!(
            "PCSX2 settings in {} need {} = true. Enable them in PCSX2's settings (ember-run does not change emulator settings).",
            path.display(),
            missing.join(", ")
        );
    }
    Ok(())
}

fn ini_value(text: &str, section: &str, key: &str) -> Option<String> {
    let mut in_section = false;
    for line in text.lines().map(str::trim) {
        if let Some(name) = line.strip_prefix('[').and_then(|l| l.strip_suffix(']')) {
            in_section = name == section;
        } else if in_section
            && let Some((k, v)) = line.split_once('=')
            && k.trim() == key
        {
            return Some(v.trim().to_ascii_lowercase());
        }
    }
    None
}

/// Name of a running PCSX2 process, if any.
fn running_emulator() -> Result<Option<String>> {
    if cfg!(windows) {
        let output = Command::new("tasklist").output()?;
        let listing = String::from_utf8_lossy(&output.stdout).to_ascii_lowercase();
        return Ok(listing
            .lines()
            .find(|line| line.starts_with("pcsx2"))
            .map(|line| {
                line.split_whitespace()
                    .next()
                    .unwrap_or("pcsx2")
                    .to_string()
            }));
    }
    let output = Command::new("ps").args(["-axo", "comm="]).output()?;
    let listing = String::from_utf8_lossy(&output.stdout);
    Ok(listing.lines().find_map(|line| {
        let name = Path::new(line.trim())
            .file_name()?
            .to_str()?
            .to_ascii_lowercase();
        (name == "pcsx2" || name == "pcsx2-qt").then_some(name)
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn staged_files_keep_their_names() {
        let names = staged_names(&[
            PathBuf::from("build/ps2-debug/runs/replay-test-1/replay.einp"),
            PathBuf::from("other.bin"),
        ])
        .unwrap();
        assert_eq!(names, vec!["replay.einp", "other.bin"]);
        assert!(staged_names(&[PathBuf::from("a/x.einp"), PathBuf::from("b/x.einp")]).is_err());
        assert!(staged_names(&[PathBuf::from("..")]).is_err());
        assert!(staged_names(&[]).unwrap().is_empty());
    }

    #[test]
    fn a_report_is_complete_at_its_end_line() {
        let mut report = ReportWait::default();
        assert!(!report.complete());

        report.observe("[    2.1] [EMBER] info game: frame 30");
        assert!(!report.complete());

        // The first FATAL line starts the report; the frames come after it.
        report.observe(
            "[    2.2] [EMBER] FATAL core: EE CPU EXCEPTION: Trap (cause 13), thread 1 (main)",
        );
        report.observe("[    2.2] [EMBER] FATAL core: #0 0x00140fc0");
        assert!(!report.complete());

        report.observe("[    2.3] [EMBER] FATAL core: crash report end");
        assert!(report.complete());
    }

    #[test]
    fn a_report_without_an_end_line_completes_after_quiet() {
        let report = ReportWait {
            last_fatal: Instant::now().checked_sub(QUIET_AFTER_FATAL),
            ended: false,
        };
        assert!(report.complete());
    }

    fn strings(args: &[&str]) -> Vec<String> {
        args.iter().map(|a| a.to_string()).collect()
    }

    #[test]
    fn joins_game_args() {
        assert_eq!(game_args(&[]).unwrap(), None);
        assert_eq!(
            game_args(&strings(&["--frames", "300"]))
                .unwrap()
                .as_deref(),
            Some("--frames 300")
        );
    }

    #[test]
    fn rejects_game_args_pcsx2_would_split() {
        assert!(game_args(&strings(&["--name", "two words"])).is_err());
        assert!(game_args(&strings(&["--name", ""])).is_err());
        assert!(game_args(&strings(&["\"quoted\""])).is_err());
        assert!(game_args(&strings(&["tab\there"])).is_err());
    }

    #[test]
    fn launches_an_elf_or_boots_an_iso() {
        let log = Path::new("/r/emulog.txt");
        let elf = launch_args(Path::new("/r/x.elf"), log, Some("--frames 60"));
        assert_eq!(
            elf,
            [
                "-batch",
                "-elf",
                "/r/x.elf",
                "-logfile",
                "/r/emulog.txt",
                "-gameargs",
                "--frames 60"
            ]
        );
        let iso = launch_args(Path::new("/r/disc.ISO"), log, None);
        assert_eq!(
            iso,
            [
                "-batch",
                "-fastboot",
                "-logfile",
                "/r/emulog.txt",
                "--",
                "/r/disc.ISO"
            ]
        );
    }

    #[test]
    fn disc_runs_with_arguments_name_the_profile() {
        let iso = Path::new("/r/disc.iso");
        assert_eq!(
            disc_boot_args(iso, &strings(&["--frames", "60"])),
            strings(&["--boot-profile", "disc", "--frames", "60"])
        );
        assert!(disc_boot_args(iso, &[]).is_empty());
        assert_eq!(
            disc_boot_args(iso, &strings(&["--boot-profile", "host"])),
            strings(&["--boot-profile", "host"])
        );
        assert_eq!(
            disc_boot_args(Path::new("/r/x.elf"), &strings(&["--frames", "60"])),
            strings(&["--frames", "60"])
        );
    }

    #[test]
    fn reads_ini_values_by_section() {
        let text = "[EmuCore]\nHostFs = true\n[Logging]\nEnableIOPConsole = false\nEnableFileLogging=True\n";
        assert_eq!(
            ini_value(text, "EmuCore", "HostFs").as_deref(),
            Some("true")
        );
        assert_eq!(
            ini_value(text, "Logging", "EnableIOPConsole").as_deref(),
            Some("false")
        );
        assert_eq!(
            ini_value(text, "Logging", "EnableFileLogging").as_deref(),
            Some("true")
        );
        assert_eq!(ini_value(text, "Logging", "HostFs"), None);
    }
}
