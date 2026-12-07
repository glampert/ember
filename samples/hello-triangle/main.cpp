// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: hello-triangle: a Gouraud-shaded triangle turning over a slowly pulsing background,
//        written once against the game framework and built unchanged for PS2 and PC.
//        PC:  hello-triangle [--frames N]   (N = 0 runs until the window closes or Esc)
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/math/math.hpp"

using namespace ember;

class HelloTriangle final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: hello-triangle";
        config.width = 640;
        config.height = 448;
        config.user_folder = "hello-triangle"; // PC: where --log-file writes
        return config;
    }

    void update(const game::FrameInfo& frame) override
    {
        m_frame = frame.index;

        if (m_frame % 600 == 0)
        {
            log::info(log::Channel::Game, "frame %u", m_frame);
        }
    }

    void render(renderer::Renderer& renderer) override
    {
        // A slow blue pulse, so a frozen picture is obvious.
        const u32 phase = m_frame % 120;
        const u32 blue = 0x30 + (phase < 60 ? phase : 120 - phase);
        renderer.set_clear_color(Color::opaque(0x20, 0x20, static_cast<u8>(blue)));

        const f32 width = static_cast<f32>(renderer.width());
        const f32 height = static_cast<f32>(renderer.height());

        // One turn every 600 frames (10 s at 60 Hz), about the triangle's centre.
        f32 s;
        f32 c;
        math::sincos(static_cast<f32>(m_frame % 600) * (math::kTwoPi / 600.0f), &s, &c);
        const Vec2 centre{ width * 0.5f, height * 0.5f };
        const auto turned = [&](f32 x, f32 y)
        {
            const Vec2 offset{ width * x, height * y };
            return centre + Vec2{ offset.x * c - offset.y * s, offset.x * s + offset.y * c };
        };

        const renderer::CanvasVertex triangle[] = {
            { turned(0.0f, -0.4f), Color::opaque(255, 0, 0) },
            { turned(0.35f, 0.3f), Color::opaque(0, 255, 0) },
            { turned(-0.35f, 0.3f), Color::opaque(0, 0, 255) },
        };
        renderer.canvas().triangles(triangle);
    }

private:
    u32 m_frame = 0;
};

EMBER_IMPL_GAME_MAIN(HelloTriangle);
