---
name: build
description: Configure and build Ember (engine, tests, samples, tools) for PS2 and/or PC with the CMake workflow presets, and fix build failures. Use when asked to build, compile, rebuild, or check that a change compiles.
---

# Build Ember

Run from the repository root; `PS2DEV` must be in the environment (it is in `~/.zshenv`).

1. Pick presets. For any engine change build **both** `ps2-debug` and `pc-debug`; the EE compile
   catches what Clang doesn't (GCC-only warnings, the EE ABI's `unsigned long` `std::uint32_t`,
   ps2sdk headers).
   ```sh
   cmake --workflow --preset ps2-debug
   cmake --workflow --preset pc-debug
   cargo build --quiet --manifest-path tools/Cargo.toml   # ember-run, ember-lint
   ```
   Other presets: `ps2-{profile,profile-lto,release,release-lto}`,
   `pc-{asan,profile,profile-lto,release,release-lto}`. Profile/Release have no asserts and
   Release no logging; build them when touching `assert.hpp`, `log.hpp`, config macros or LTO.
2. Outputs: `build/<preset>/bin/<target>[.elf]`.
3. Warnings are errors. Fix the code, never add `-Wno-*` or pragmas
   (`.claude/rules/cpp-style.md` lists the usual fixes). A VU program that fails to compile fails
   the build; read oxide-vusl's message.
4. A broken configure (e.g. after changing toolchain files) is fixed with `rm -rf build/<preset>`
   and re-running the workflow.
5. Before calling it done: run `tools/target/debug/ember-lint` and the `test` skill.

Report which presets you built and their results; don't claim a preset you didn't build.
