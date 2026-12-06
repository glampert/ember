---
name: test
description: Run Ember's unit tests on PC (ASan/UBSan) and on the PS2 build in PCSX2 via ember-run, and write new EMBER_TEST cases. Use when asked to test, verify, or add tests.
---

# Test Ember

## Run

```sh
cmake --workflow --preset pc-asan                      # build + run unit tests under ASan/UBSan (-O1)
tools/target/debug/ember-run test build/pc-asan/bin/ember-unit-tests -- Suite.Name   # filtered
cmake --workflow --preset pc-coverage                  # core line coverage; fails below 90%
cmake --workflow --preset ps2-debug && cargo build -q --manifest-path tools/Cargo.toml
tools/target/debug/ember-run test build/ps2-debug/bin/ember-unit-tests.elf           # PCSX2
tools/target/debug/ember-run test build/ps2-debug/bin/ember-unit-tests.elf -- --filter Suite.   # PCSX2, filtered
```

- `ember-run test` passes only with `EMBER_TESTS_DONE passed=N failed=0` (N > 0), no FATAL line, no
  emulator fault and a clean exit. Its exit code: 0 pass, 1 fail, 2 environment error.
- PCSX2 rules (`.claude/rules/testing.md`): one emulator at a time; ember-run refuses if another
  PCSX2 is open: tell the user rather than closing it. Never change PCSX2 settings. A `TLB Miss`
  in `_request_end` during `host:` IO is a known emulator flake: re-run once before debugging.
- Artefacts (staged ELF, `emulog.txt`) are in `build/ps2-debug/runs/<name>-<time>/`.

## Write tests

- Put them in `engine/tests/unit/<module>_tests.cpp` (mirror the module path) and add the file to
  `engine/tests/CMakeLists.txt`. The same source builds for PC and PS2.
- `EMBER_TEST(Suite, Name) { ... }` with `EMBER_CHECK(cond)`, `EMBER_CHECK_EQ(a, b)`,
  `EMBER_CHECK_NEAR(a, b, eps)`, and `EMBER_REQUIRE(cond)` (returns from the test; use after an
  `init()` the rest depends on).
- Float expectations use tolerances; golden float values come from target runs (the EE truncates
  and has no NaN/Inf).
- Prove a new test can fail (break the code under test once, see it fail, restore).

Report what ran where: "pc-asan: 13/13 pass; PCSX2: 13/13 pass" — and that PCSX2 is not hardware.
