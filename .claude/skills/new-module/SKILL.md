---
name: new-module
description: Add a new engine module or source file following Ember's layout, namespaces, platform dispatch and test conventions. Use when creating new engine subsystems, headers or platform backends.
---

# Add an engine module

1. **Find its place** in [docs/architecture/](../../../docs/architecture/overview.md): the module's
   namespace and folder come from there (`ember::sys::fs` → shared code in `engine/sys/fs/`, PS2
   in `engine/ps2/sys/fs/`, PC in `engine/pc/sys/fs/`). Don't invent a namespace the docs don't
   have; if one is needed, update the docs in the same change.
2. **File header**: the banner used across the engine (`// ===` / `// Ember Engine: A PlayStation 2 Game Engine` /
   `// License: MIT OR Apache-2.0` / `// File: file.hpp|.cpp` / `// Brief: ...` / `// ===`),
   then `#pragma once` for headers.
   Ported third-party code keeps its own license line and notice.
3. **Includes**: `#include "ember/engine/..."` only; never include `engine/ps2/...` or
   `engine/pc/...` from shared code. Go through a dispatch header (`engine/<module>.hpp` with
   `#if EMBER_PLATFORM_PS2 ... #elif EMBER_PLATFORM_PC ... #endif`).
4. **Platform parity**: both platforms define the same class and member names; no virtuals or
   concepts for parity (decision D-12).
5. **CMake**: add sources to `engine/CMakeLists.txt` (`ember_engine`), platform files inside
   `if(EMBER_PLATFORM_PS2)` / `else()` blocks. ps2sdk libraries the module needs go on
   `ember_engine` with `target_link_libraries(... PUBLIC <lib>)` under the PS2 branch.
6. **Style and rules**: `.claude/rules/cpp-style.md` (naming, banned std headers, no `double`,
   `mem::Tag` allocations once M1's heap exists, `EMBER_VERIFY` vs `EMBER_ASSERT`), plus the
   area's rule file (gs-renderer, iop, memory, ...).
7. **Tests**: `engine/tests/unit/<module>_tests.cpp`, added to `engine/tests/CMakeLists.txt`.
8. **Ported code**: record the source in `docs/reuse.md` and keep a "Derived from" note in the file.
9. Run `clang-format -i` on the new files, then the `build` skill (ps2-debug and pc-debug, which
   also refreshes `compile_commands.json` for IntelliSense) and the `test` skill.
