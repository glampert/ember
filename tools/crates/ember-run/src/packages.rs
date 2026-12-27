// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: packages.rs
// Brief: A program's asset packages (ember_add_package, D-68), brought into a PCSX2 run.
// ================================================================================================

//! The build cooks a program's packages into `<bin>/packages/<stem>/`, and the program mounts them
//! as `data/packages/<stem>/<name>.epk`. On PC `data/` is the executable's folder, so they are
//! already there; in PCSX2 `data/` is the run folder, so they are copied in before launch.

use anyhow::{Context, Result};
use std::fs;
use std::path::{Path, PathBuf};

/// `packages/<stem>`: where a program's packages sit under `data/`.
pub fn relative_dir(executable: &Path) -> Result<PathBuf> {
    let stem = executable
        .file_stem()
        .and_then(|s| s.to_str())
        .with_context(|| format!("{}: no file name", executable.display()))?;
    Ok(Path::new("packages").join(stem))
}

/// Before a PCSX2 run: the `.epk` files beside the ELF into the run folder. Returns how many.
pub fn stage(executable: &Path, run_dir: &Path) -> Result<usize> {
    let relative = relative_dir(executable)?;
    let from = executable
        .parent()
        .unwrap_or_else(|| Path::new("."))
        .join(&relative);
    if !from.is_dir() {
        return Ok(0);
    }

    let mut files = Vec::new();
    for entry in fs::read_dir(&from).with_context(|| format!("cannot list {}", from.display()))? {
        let path = entry?.path();
        if path.is_file()
            && path
                .extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("epk"))
        {
            files.push(path);
        }
    }
    if files.is_empty() {
        return Ok(0);
    }
    files.sort();

    let to = run_dir.join(&relative);
    fs::create_dir_all(&to).with_context(|| format!("cannot make {}", to.display()))?;
    for file in &files {
        let name = file.file_name().context("no file name")?;
        fs::copy(file, to.join(name))
            .with_context(|| format!("cannot copy {} to {}", file.display(), to.display()))?;
    }
    Ok(files.len())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn stages_only_the_programs_own_packages() {
        let root = std::env::temp_dir().join(format!("ember-run-packages-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let bin = root.join("bin");
        fs::create_dir_all(bin.join("packages/game")).unwrap();
        fs::create_dir_all(bin.join("packages/other")).unwrap();
        fs::write(bin.join("packages/game/main.epk"), b"a").unwrap();
        fs::write(bin.join("packages/game/notes.txt"), b"b").unwrap();
        fs::write(bin.join("packages/other/x.epk"), b"c").unwrap();

        let run = root.join("run");
        assert_eq!(stage(&bin.join("game.elf"), &run).unwrap(), 1);
        assert_eq!(fs::read(run.join("packages/game/main.epk")).unwrap(), b"a");
        assert!(!run.join("packages/game/notes.txt").exists());
        assert!(!run.join("packages/other").exists());
        assert_eq!(stage(&bin.join("none.elf"), &run).unwrap(), 0);

        let _ = fs::remove_dir_all(&root);
    }
}
