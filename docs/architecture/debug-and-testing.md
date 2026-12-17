# Debugging, Developer Tooling Hooks and Testing

See [overview.md](overview.md) and [tools.md](tools.md).

## 1. ImGui (`ember::debug`)

Dear ImGui runs on both platforms when `EMBER_ENABLE_IMGUI` is set (Debug always, Profile
optionally, never Release).

```cpp
namespace ember::debug {
class ImGuiLayer {
public:
    bool init(renderer::Renderer& renderer);
    void begin_frame(const sys::input::InputFrame& input, f32 dt);
    void end_frame();                      // renders ImDrawData through renderer::Canvas
    bool wants_input() const;              // the game ignores input while a window has focus
};
class Window {                             // engine and game debug windows register themselves
public:
    virtual ~Window() = default;
    virtual const char* title() const = 0;
    virtual void draw() = 0;
};
void register_window(Window* window);
}
```

- **Memory.** ImGui allocates from a dedicated debug arena (`mem::Tag::ImGui`, about 1.5 MiB)
  that is not counted against shipping budgets. `IM_ASSERT` maps to `EMBER_ASSERT`.
- **PS2 rendering.** `ImDrawData` is drawn through `renderer::Canvas`: GIF PACKED, a scissor
  per command, and the font atlas as a PSMT8 texture with an alpha CLUT.
- **Controller navigation.** `ImGuiConfigFlags_NavEnableGamepad`, fed from
  `sys::input::PadState`. A pad button combination toggles the overlay.
- **Built-in windows:** frame stats, CPU profiler, memory ledgers per tag, VRAM map, texture
  cache stats, streaming queue, audio voices and streams, ECS inspector, log console, and
  debug variables.
- ImGui uses `double` for time, which is soft-float on the EE. That is acceptable in debug
  builds only.

## 2. Debug link and MCP

**Engine side** (`ember::net::DebugLink`, `EMBER_ENABLE_DEBUG_LINK`):
- Transport: length-prefixed JSON-RPC 2.0 over TCP.
  - PC: sockets.
  - PS2: netman + smap + ps2ip modules, loaded on demand. It works on a real console over
    Ethernet and in PCSX2 with DEV9 networking.
- Methods: `engine.info`, `stats.get`, `var.get`, `var.set`, `cmd.exec`, `capture.screenshot`,
  `input.inject`, `input.record`, `input.play`, `assets.list`, `mem.ledger`, `log.tail`.
- Runs on the network thread, below the loader in priority. Requests are queued and handled on
  the main thread at the frame boundary.

**Host side** (`tools/crates/ember-mcp`): a stdio MCP server for coding agents.
- Tools: `build`, `test`, `cook`, `launch` (pc | pcsx2 | ps2 via ps2client), `screenshot`,
  `stats`, `set_var`, `send_input`, `read_log`.
- **v0** (milestone M2) only wraps `ember-run`: build, launch, collect logs and captures. **v1**
  (milestone M11) also talks to a running engine through the debug link.

## 3. Unit test framework (`engine/test/`)

The framework needs no exceptions and runs on host and target.

```cpp
#define EMBER_TEST(suite, name)                                                              \
    static void ember_test_##suite##_##name(::ember::test::Context& ember_ctx);              \
    static ::ember::test::Registrar ember_reg_##suite##_##name{#suite, #name,                \
                                                               ember_test_##suite##_##name}; \
    static void ember_test_##suite##_##name(::ember::test::Context& ember_ctx)
#define EMBER_CHECK(cond)          ember_ctx.check(static_cast<bool>(cond), #cond, __FILE__, __LINE__)
#define EMBER_CHECK_EQ(a, b)       ember_ctx.check_eq((a), (b), #a, #b, __FILE__, __LINE__)
#define EMBER_CHECK_NEAR(a, b, e)  ember_ctx.check_near((a), (b), (e), #a, #b, __FILE__, __LINE__)
#define EMBER_REQUIRE(cond)        do { if (!EMBER_CHECK(cond)) { return; } } while (0)

EMBER_TEST(HashMap, InsertFindErase) {
    HashMap<u32, u32> map;
    EMBER_REQUIRE(map.init(64, mem::Tag::Tests));
    map.insert(7, 42);
    EMBER_CHECK_EQ(*map.find(7), 42u);
    map.erase(7);
    EMBER_CHECK(map.find(7) == nullptr);
}
```

- **Registration.** Registrars are static objects linked into an intrusive list, so registration
  allocates nothing. Test executables link their test objects whole-archive, so the linker
  cannot drop registrations.
- **Failure handling.** `EMBER_CHECK` records the failure and continues. `EMBER_REQUIRE`
  returns from the test body, which is how a test aborts without exceptions.
- **Leak check.** The runner snapshots `mem::ledger_snapshot()` before and after each test and
  fails the test, naming the tag, if any ledger changed.
- **Runner.** It takes a suite/name filter and prints:
  ```
  [EMBER-TEST] PASS HashMap.InsertFindErase
  [EMBER-TEST] FAIL Math.Atan2 (engine/tests/unit/math_tests.cpp:88: |a - b| = 0.0021 > 0.001)
  EMBER_TESTS_DONE passed=241 failed=1
  ```
  `ember-run` parses these lines from stdout (PC), from PCSX2's log (`-batch`, `host:`
  enabled), or from ps2client on a real console.
- **Where tests live.** Unit tests are in `engine/tests/unit/`, mirroring the module layout.
  The same sources build for host and target.

## 4. Smoketests (`engine/tests/smoke/`)

Smoketests load whole scenes and exercise modules together.

```cpp
EMBER_SMOKETEST(Graybox, WalkTheCourse) {
    SmokeScene scene;
    EMBER_REQUIRE(scene.load("data/levels/graybox.epk"));
    EMBER_REQUIRE(scene.play_input("data/tests/graybox_course.einp"));   // InputReplay::play_from; BlockingAtFence mode
    scene.run_until_end([&](u32 frame) {
        if (frame == 600) { EMBER_CHECK(scene.capture_matches("graybox_course_600", kTolerance)); }
    });
    scene.unload();
    EMBER_CHECK(scene.ledgers_at_baseline());
}
```

Each smoketest:
- loads a scene;
- plays an `.einp` input recording (system.md §5, D-53), checking its per-frame state hashes;
- captures frames at marked points and compares them with reference images, within a
  tolerance;
- unloads the scene and asserts that memory ledgers are back to baseline;
- on hardware runs, also asserts frame-time budgets.

Reference images are stored per platform. PS2 references come from the software renderer in
PCSX2 or from hardware captures.

**What exists now (R5, D-65).** The comparison is built and used by games before scenes exist:
`renderer::decode_png` reads a reference (8-bit RGB, any row filter, CRCs and Adler-32 checked),
`renderer::compare_images` measures a capture against it channel by channel, and
`renderer::make_diff_image` draws the pixels over tolerance in red. `game::Smoketest`
(`engine/game/smoketest.hpp`) captures a game's listed frames under `--smoketest` and compares
each whole with `data/references/<game>/frame-NNNN.png` (within 4 a channel, at most 0.1% of
pixels over, none over 64), logging `<game>: smoketest PASS|FAIL`; a missing reference fails.
`--bless` writes the captures to `user/references/<game>/` instead. References live in the
source tree per platform (`samples/bump-cube/references/{pc,ps2}/`), are copied beside the
executable by `ember_add_game_references`, and reach a PCSX2 run through ember-run, which also
blesses (`ember-run run x --bless <dir>`). bump-cube's PS2 references are PCSX2's hardware
renderer's (the user's configuration) until console captures replace them. `EMBER_SMOKETEST` and
`SmokeScene` come with M4's scenes and use the same comparison.

## 5. Where tests run

| Environment | What | Notes |
|---|---|---|
| PC `pc-asan` (`-O1`, ASan + UBSan) | all unit tests, smoketests | CI on every push |
| PC `pc-coverage` (`-O0`, Clang source-based coverage) | unit tests; core's line coverage (§5.1) | CI on every push |
| PC debug/release (Windows/macOS/Linux) | unit tests | CI |
| PCSX2 `-batch -elf` with HostFs | unit tests, smoketests | CI once stable; models neither the EE cache nor GS/VU timing, and does not catch VU double-buffer overruns |
| Real PS2 (ps2link/ps2client, or USB/HDD via wLaunchELF) | unit tests, smoketests, frame-time gates | required for milestone gates |

PCSX2 caveats from the earlier ports:
- EE work was 1.56× slower on hardware than PCSX2 suggested.
- Large-ST precision artifacts do not show in PCSX2.
- Its hardware renderer caches render targets. Use the software renderer when a capture looks
  stale.
- A `TLB Miss` in `_request_end` during `host:` IO is a known flake; re-run before
  investigating.

### 5.1 Coverage

`cmake --workflow --preset pc-coverage` builds the unit tests with Clang's source-based coverage,
runs them, and reports line coverage per file for core (D-43): the top level of `engine/`,
`containers`, `json`, `math`, `mem`, `profile`, `test` and `time`, with their host backends
`pc/mem` and `pc/time`. The run fails below `EMBER_COVERAGE_THRESHOLD` (90%). The table is printed,
and per-line HTML goes to `build/pc-coverage/coverage/html/index.html`.

What the figure cannot see:
- **Fatal paths** (`fatal_error`, failed asserts) halt the process, so they count as uncovered.
- **Folded constants.** A `constexpr` function called with constant operands is evaluated at compile
  time, so its lines count as uncovered although a test checks the result. On the EE that check
  then tests the compiler's arithmetic, not the target's: pass the operands through
  `math_tests::opaque()`.
- **Code no test instantiates** (a template, an inline function no test includes) has no coverage
  records, so it neither counts against the figure nor shows in it.
- Only the PC side of platform code runs; PS2 code is checked in PCSX2.
