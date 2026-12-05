---
name: run
description: Launch an Ember sample (e.g. hello-triangle) in PCSX2 or natively on PC with ember-run and read its log. Use when asked to run, launch or try a sample or the engine.
---

# Run a sample

```sh
cmake --workflow --preset ps2-debug && cargo build -q --manifest-path tools/Cargo.toml
tools/target/debug/ember-run run build/ps2-debug/bin/<sample>.elf --timeout 30 -- --frames 300  # PCSX2
cmake --workflow --preset pc-debug
tools/target/debug/ember-run run build/pc-debug/bin/<sample> -- --frames 120     # PC
```

- `.elf` files run in PCSX2 (`-batch -elf <staged elf> -logfile <run dir>/emulog.txt`); the
  engine's lines (`[EMBER] ...`) stream to stdout. `--full-log` shows all emulator output.
- Arguments after `--` reach the program on both platforms (PCSX2 gets them via `-gameargs`; no
  whitespace inside an argument). The run stops when the engine logs `Goodbye (exit code N)`, so
  `--frames N` ends a PCSX2 run on its own, after the profiler report (Debug, Profile).
- When you (an agent) run PCSX2, always pass `--frames` or `--timeout` (both, ideally): without
  them a run lasts until the window closes. Check first that no other PCSX2 is running; ember-run refuses if one is.
- You cannot see the emulator window. Judge from the log (and engine VRAM captures once M3
  provides them); ask the user to look when only eyes can tell (e.g. "is the triangle drawn?").
- In VS Code the user runs a sample with F5 ("Run sample in PCSX2" or "Debug sample on PC (lldb)").
  New samples must be added to the `sample` input in `.vscode/launch.json`.
