// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: smoketest.hpp
// Brief: A game's capture-against-reference check (D-65): fixed frames captured and compared whole
//        with reference images committed per platform, or written out to bless new ones.
//
// A game that knows its frames (a scene that follows the frame number) lists them and calls
// frame() at the start of every render():
//
//   bool init() override { m_smoketest.init("bump-cube", kFrames); ... }
//   void render(Renderer& renderer) override
//   {
//       switch (m_smoketest.frame(renderer, m_frame))
//       {
//       case game::SmoketestStatus::Passed: request_quit(0); break;
//       case game::SmoketestStatus::Failed: request_quit(1); break;
//       default: break;
//       }
//       ...draw the frame...
//   }
//
// `--smoketest` compares each listed frame with data/references/<name>/frame-NNNN.png (the
// executable's folder on PC, the run folder in PCSX2: ember_add_game_references and ember-run put
// them there), logging "<name>: smoketest frame N PASS|FAIL (...)" and then
// "<name>: smoketest PASS|FAIL". A missing reference is a failure. A failing frame writes its
// capture and a diff picture (renderer::make_diff_image) to user/captures/.
// `--smoketest --bless` writes the captures to user/references/<name>/ instead, where
// `ember-run --bless <dir>` collects them.
//
// The comparison is whole-picture (testing.md): a frame passes when at most `max_over` pixels in a
// thousand have a channel more than `channel` apart and no channel is more than `max_error` apart.
// ================================================================================================
#pragma once

#include "ember/engine/renderer/image.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::renderer
{
class Renderer;
}

namespace ember::game
{

enum class SmoketestStatus : u8
{
    Off,     // no --smoketest: draw as usual
    Running, // frames still to capture or check
    Passed,  // every frame matched (or, blessing, was written)
    Failed,
};

struct SmoketestTolerance
{
    u8 channel = 4;    // a pixel is over when a channel is more than this apart
    u32 max_over = 1;  // pixels over, per thousand, a frame may have
    u8 max_error = 64; // and no channel further apart than this
};

class Smoketest final
{
public:
    // How many frames a smoketest may list.
    static constexpr u32 kMaxFrames = 8;

    Smoketest() = default;
    Smoketest(const Smoketest&) = delete;
    Smoketest& operator=(const Smoketest&) = delete;

    // Reads --smoketest and --bless. `name` names the reference folder and the log lines, and must
    // stay alive; `frames` rise and are copied. False (logged) for a bad list.
    bool init(const char* name, std::span<const u32> frames, const SmoketestTolerance& tolerance = {});

    bool active() const { return m_active; }
    bool blessing() const { return m_bless; }

    // Call at the start of each render() with the frame about to be drawn: checks the capture the
    // last listed frame produced, then requests a capture if this frame is listed.
    SmoketestStatus frame(renderer::Renderer& renderer, u32 frame);

private:
    bool check(u32 frame);

    const char* m_name = "";
    u32 m_frames[kMaxFrames] = {};
    u32 m_count = 0;
    u32 m_next = 0;    // the next listed frame to capture
    u32 m_pending = 0; // the frame whose capture is due, when m_waiting
    bool m_waiting = false;
    u32 m_failures = 0;
    bool m_active = false;
    bool m_bless = false;
    SmoketestTolerance m_tolerance;
    renderer::Image m_capture;
};

} // namespace ember::game
