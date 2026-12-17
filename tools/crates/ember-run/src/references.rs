// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: references.rs
// Brief: Smoketest references (game::Smoketest, D-65): brought into a PCSX2 run, and blessed back
//        into the source tree.
// ================================================================================================

//! A game reads its references from `data/references/<name>/` and, blessing, writes new ones to
//! `user/references/<name>/` (`<name>` is the executable's stem). On PC `data/` is the executable's
//! folder, where `ember_add_game_references` copies them; in PCSX2 `data/` and `user/` are the run
//! folder, so the references are copied in before launch and the blessed ones copied out after.

use anyhow::{Context, Result, bail};
use std::fs;
use std::path::{Path, PathBuf};

/// `references/<stem>`: where a program's references sit under `data/` and `user/`.
pub fn relative_dir(executable: &Path) -> Result<PathBuf> {
    let stem = executable
        .file_stem()
        .and_then(|s| s.to_str())
        .with_context(|| format!("{}: no file name", executable.display()))?;
    Ok(Path::new("references").join(stem))
}

/// The PNG files directly inside `dir`, sorted by name; none when it does not exist.
fn pngs(dir: &Path) -> Result<Vec<PathBuf>> {
    if !dir.is_dir() {
        return Ok(Vec::new());
    }
    let mut files = Vec::new();
    for entry in fs::read_dir(dir).with_context(|| format!("cannot list {}", dir.display()))? {
        let path = entry?.path();
        if path.is_file()
            && path
                .extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("png"))
        {
            files.push(path);
        }
    }
    files.sort();
    Ok(files)
}

/// Copies every PNG in `from` into `to` (made if missing); returns how many.
fn copy_pngs(from: &Path, to: &Path) -> Result<usize> {
    let files = pngs(from)?;
    if files.is_empty() {
        return Ok(0);
    }
    fs::create_dir_all(to).with_context(|| format!("cannot make {}", to.display()))?;
    for file in &files {
        let name = file.file_name().context("no file name")?;
        fs::copy(file, to.join(name))
            .with_context(|| format!("cannot copy {} to {}", file.display(), to.display()))?;
    }
    Ok(files.len())
}

/// Before a PCSX2 run: the references beside the ELF (`<bin>/references/<stem>/`) into the run
/// folder, where the program reads them as `data/references/<stem>/`. Returns how many.
pub fn stage(executable: &Path, run_dir: &Path) -> Result<usize> {
    let relative = relative_dir(executable)?;
    let beside = executable
        .parent()
        .unwrap_or_else(|| Path::new("."))
        .join(&relative);
    copy_pngs(&beside, &run_dir.join(&relative))
}

/// After a blessing run: the references the program wrote under `user/` (`user_root`) into
/// `destination`. A blessing that wrote nothing is an error, never an empty success.
pub fn bless(executable: &Path, user_root: &Path, destination: &Path) -> Result<usize> {
    let written = user_root.join(relative_dir(executable)?);
    let count = copy_pngs(&written, destination)?;
    if count == 0 {
        bail!(
            "the program wrote no references to {} (does it run a game::Smoketest named after the executable?)",
            written.display()
        );
    }
    Ok(count)
}

/// The arguments a blessing run passes: the caller's, plus `--smoketest` and `--bless` if missing.
pub fn bless_args(args: &[String]) -> Vec<String> {
    let mut out = args.to_vec();
    for flag in ["--smoketest", "--bless"] {
        if !out.iter().any(|a| a == flag) {
            out.push(flag.to_string());
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    /// A fresh folder under the system's temporary folder, removed on drop.
    struct Scratch(PathBuf);

    impl Scratch {
        fn new(name: &str) -> Scratch {
            let stamp = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let dir = std::env::temp_dir()
                .join(format!("ember-run-{name}-{}-{stamp}", std::process::id()));
            fs::create_dir_all(&dir).unwrap();
            Scratch(dir)
        }
    }

    impl Drop for Scratch {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn references_live_under_the_executables_stem() {
        assert_eq!(
            relative_dir(Path::new("build/ps2-debug/bin/bump-cube.elf")).unwrap(),
            Path::new("references/bump-cube")
        );
        assert_eq!(
            relative_dir(Path::new("build/pc-debug/bin/bump-cube")).unwrap(),
            Path::new("references/bump-cube")
        );
    }

    #[test]
    fn staging_copies_the_pngs_beside_the_elf() {
        let scratch = Scratch::new("stage");
        let bin = scratch.0.join("bin");
        let elf = bin.join("bump-cube.elf");
        let run = scratch.0.join("run");
        fs::create_dir_all(bin.join("references/bump-cube")).unwrap();
        fs::create_dir_all(&run).unwrap();
        fs::write(&elf, b"elf").unwrap();

        // None yet: nothing staged, no folder made.
        assert_eq!(stage(&elf, &run).unwrap(), 0);
        assert!(!run.join("references").exists());

        fs::write(bin.join("references/bump-cube/frame-0060.png"), b"a").unwrap();
        fs::write(bin.join("references/bump-cube/frame-0120.png"), b"b").unwrap();
        fs::write(bin.join("references/bump-cube/notes.txt"), b"c").unwrap();
        assert_eq!(stage(&elf, &run).unwrap(), 2);
        assert_eq!(
            fs::read(run.join("references/bump-cube/frame-0120.png")).unwrap(),
            b"b"
        );
        assert!(!run.join("references/bump-cube/notes.txt").exists());
    }

    #[test]
    fn blessing_copies_what_the_program_wrote() {
        let scratch = Scratch::new("bless");
        let elf = scratch.0.join("bin/bump-cube");
        let user = scratch.0.join("run");
        let destination = scratch.0.join("samples/bump-cube/references/pc");

        // A run that wrote nothing is an error.
        assert!(bless(&elf, &user, &destination).is_err());

        fs::create_dir_all(user.join("references/bump-cube")).unwrap();
        fs::write(user.join("references/bump-cube/frame-0060.png"), b"new").unwrap();
        fs::create_dir_all(&destination).unwrap();
        fs::write(destination.join("frame-0060.png"), b"old").unwrap();

        assert_eq!(bless(&elf, &user, &destination).unwrap(), 1);
        assert_eq!(
            fs::read(destination.join("frame-0060.png")).unwrap(),
            b"new"
        );
    }

    #[test]
    fn bless_args_add_the_flags_once() {
        let args = bless_args(&["--frames".to_string(), "300".to_string()]);
        assert_eq!(args, ["--frames", "300", "--smoketest", "--bless"]);
        let again = bless_args(&args);
        assert_eq!(again, args);
    }
}
