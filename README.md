<h1 align="center">
  <img src="docs/images/ember-engine-logo.png" alt="Ember Engine" width="720">
</h1>

A hobby PlayStation 2 game engine in modern C++ and Rust.

Ember Engine (EE) is a reference to the PS2's Emotion Engine. It targets the PS2
hardware: 32 MB of RAM, 4 MB of VRAM, VU1 microprograms, IOP modules, 60fps NTSC /
50fps PAL and hi-res rendering. A PC build (with Vulkan, glfw, miniaudio) serves
as the development host and test platform.

Ember Engine's runtime is written in modern C++ while its tooling is in Rust.

**Status:** See [docs/roadmap.md](docs/roadmap.md).

## Quick start

```sh
git clone --recursive <repo-url> ember        # the directory must be named "ember"
cd ember
cmake --workflow --preset ps2-debug           # needs the ps2dev toolchain ($PS2DEV)
cmake --workflow --preset pc-debug
cargo build --manifest-path tools/Cargo.toml
tools/target/debug/ember-run run build/ps2-debug/bin/hello-triangle.elf    # on PCSX2
tools/target/debug/ember-run test build/ps2-debug/bin/ember-unit-tests.elf
```

The full environment, presets and workflow are in [AGENTS.md](AGENTS.md). The architecture
starts at [docs/architecture/overview.md](docs/architecture/overview.md).

## Using Ember in a game

Add Ember as a git submodule named `ember`, then:

```cmake
add_subdirectory(external/ember)
ember_add_game_executable(my_game SOURCES src/main.cpp)
```

The game implements `ember::game::Game`; the engine owns `main()`, the platform setup and the
frame loop, so the same source builds for PS2 and PC
([samples/hello-triangle](samples/hello-triangle/main.cpp)):

```cpp
#include "ember/engine/game/game.hpp"

class MyGame final : public ember::game::Game
{
    void update(const ember::game::FrameInfo& frame) override { /* ... */ }
    void render(ember::renderer::Renderer& renderer) override { /* renderer.canvas().triangles(...) */ }
};

EMBER_IMPL_GAME_MAIN(MyGame)
```

See [docs/architecture/build.md §4](docs/architecture/build.md#4-consuming-ember-as-a-git-submodule).

## License

Licensed under either of [MIT](LICENSE-MIT) or [Apache-2.0](LICENSE-APACHE), at your option.
Third-party code in `external/` keeps its own licenses ([docs/reuse.md](docs/reuse.md)).
