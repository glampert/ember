// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: replay-test: the M2 gate's input record → replay check (system.md §5, D-53). A small
//        deterministic simulation, six bodies in a box: pad 0's left stick pushes the selected
//        one, Cross selects the next, the right stick blows on all of them, walls bounce them
//        with a seeded jitter. Its state hash goes into every recorded frame, and a playback
//        checks it frame by frame.
//
//   replay-test --synthetic-input 7 --record-input user/replay.einp --frames 600   record
//   replay-test --play-input user/replay.einp                                       PASS or FAIL
//   replay-test --play-input user/replay.einp --replay-perturb 300                  must FAIL at 300
//
// --replay-perturb N nudges a body on frame N, so the playback's hash check can be seen failing.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/input.hpp"
#include "ember/engine/sys/input/replay.hpp"

using namespace ember;
using sys::input::PadButton;
using sys::input::PadPort;

namespace
{

constexpr u32 kBodies = 6;
constexpr f32 kWidth = 640.0f;
constexpr f32 kHeight = 448.0f;
constexpr f32 kRadius = 12.0f;
constexpr f32 kPush = 0.4f;
constexpr f32 kWind = 0.05f;
constexpr f32 kDrag = 0.98f;

struct Body
{
    f32 x;
    f32 y;
    f32 vx;
    f32 vy;
};

} // namespace

class ReplayTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: replay-test";
        config.user_folder = "replay-test";
        return config;
    }

    bool init() override
    {
        m_pads.init(); // false without a driver: playback and synthetic input need none
        for (u32 i = 0; i < kBodies; ++i)
        {
            m_bodies[i] =
                Body{ 80.0f + 90.0f * static_cast<f32>(i), 120.0f + 40.0f * static_cast<f32>(i % 3), 0.0f, 0.0f };
        }

        m_perturb_frame = sys::cmdline::flag_u32("--replay-perturb", 0);
        return true;
    }

    void shutdown() override { m_pads.shutdown(); }

    game::InputHook& input_hook() override { return m_replay; }

    void update(const game::FrameInfo& frame) override
    {
        const sys::input::PadState& pad = m_pads.state(PadPort::Port0);
        if (pad.was_pressed(PadButton::Cross))
        {
            m_selected = (m_selected + 1) % kBodies;
        }

        Body& selected = m_bodies[m_selected];
        selected.vx += pad.left_x * kPush;
        selected.vy += pad.left_y * kPush;

        for (Body& body : m_bodies)
        {
            body.vx = (body.vx + pad.right_x * kWind) * kDrag;
            body.vy = (body.vy + pad.right_y * kWind) * kDrag;
            body.x += body.vx;
            body.y += body.vy;
            bounce(body.x, body.vx, kWidth);
            bounce(body.y, body.vy, kHeight);
        }

        if (m_perturb_frame != 0 && frame.index == m_perturb_frame)
        {
            m_bodies[0].x += 1.0f;
            log::info(log::Channel::Game, "replay-test: body 0 nudged on frame %u", frame.index);
        }
    }

    u64 state_hash() const override
    {
        u64 hash = fnv1a64_bytes(m_bodies, sizeof(m_bodies));
        hash = fnv1a64_bytes(&m_selected, sizeof(m_selected), hash);
        hash = fnv1a64_bytes(&m_rng, sizeof(m_rng), hash);
        return hash != 0 ? hash : 1; // 0 means no hash
    }

    void render(renderer::Renderer& renderer) override
    {
        renderer.set_clear_color(Color::opaque(0x18, 0x18, 0x28));
        for (u32 i = 0; i < kBodies; ++i)
        {
            const Body& body = m_bodies[i];
            const Color color = i == m_selected ? Color::opaque(255, 220, 64) : Color::opaque(64, 160, 255);
            const renderer::CanvasVertex triangle[] = {
                { Vec2{ body.x, body.y - kRadius }, color },
                { Vec2{ body.x + kRadius, body.y + kRadius }, color },
                { Vec2{ body.x - kRadius, body.y + kRadius }, color },
            };
            renderer.canvas().triangles(triangle);
        }
    }

private:
    // Off a wall: the velocity reversed and a little jitter from the seeded RNG, so the state
    // depends on the order of every bounce.
    void bounce(f32& position, f32& velocity, f32 limit)
    {
        if (position < kRadius || position > limit - kRadius)
        {
            position = position < kRadius ? kRadius : limit - kRadius;
            m_rng ^= m_rng << 13;
            m_rng ^= m_rng >> 17;
            m_rng ^= m_rng << 5;
            const f32 jitter = static_cast<f32>(m_rng % 64u) * (1.0f / 256.0f);
            velocity = -velocity * (0.9f + jitter * 0.1f);
        }
    }

    sys::input::Pads m_pads;
    sys::input::InputReplay m_replay{ &m_pads, nullptr };
    Body m_bodies[kBodies] = {};
    u32 m_selected = 0;
    u32 m_rng = 0x9E3779B9u;
    u32 m_perturb_frame = 0;
};

EMBER_IMPL_GAME_MAIN(ReplayTest)
