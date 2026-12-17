// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: font-test: the engine's debug font (Renderer::debug_font, D-62) for judging by eye in
//        each display mode, ideally on a TV (interlace flicker and composite blur show only there).
//
//   ember-run run build/ps2-debug/bin/font-test.elf -- --capture 30 --frames 40
//   build/pc-debug/bin/font-test --capture 30 --frames 40
//   ... --interlace frame (FRAME mode: 448 canvas lines on 224), --video 480p
//
// The top half is the flat background, the bottom half a busy one (stripes and a gradient band):
// every printable ASCII character at scale 1, a line at scale 2, and the stats overlay
// (renderer::draw_stats) at the top.
// ================================================================================================

#include "ember/engine/game/game.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

constexpr const char* kCapitals = "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789";
constexpr const char* kSmall = "abcdefghijklmnopqrstuvwxyz";
constexpr const char* kPunctuation = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
constexpr Color kText = Color::opaque(235, 235, 235);
constexpr Color kAccent = Color::opaque(255, 210, 90);
constexpr Color kBackground = Color::opaque(20, 22, 30);

// Stripes and a gradient band from y0 to y1: the kind of picture overlay text sits on.
void busy_background(Canvas& canvas, f32 width, f32 y0, f32 y1)
{
    u32 stripe = 0;
    for (f32 x = 0.0f; x < width; x += 12.0f, ++stripe)
    {
        const Color c = stripe % 2 == 0 ? Color::opaque(90, 110, 150) : Color::opaque(170, 150, 90);
        canvas.rect({ x, y0, 12.0f < width - x ? 12.0f : width - x, y1 - y0 }, c);
    }

    const f32 h = y1 - y0;
    const Color light = Color::opaque(240, 240, 240);
    const Color dark = Color::opaque(10, 10, 10);
    const CanvasVertex band[6] = {
        { { 0.0f, y0 + h * 0.2f }, light }, { { width, y0 + h * 0.5f }, dark }, { { 0.0f, y0 + h * 0.5f }, light },
        { { 0.0f, y0 + h * 0.5f }, light }, { { width, y0 + h * 0.5f }, dark }, { { width, y0 + h * 0.8f }, dark },
    };
    canvas.triangles(band);
}

// The character set and a scale-2 line at (x, y). Returns the y under them.
f32 sample_text(Canvas& canvas, FontId font, f32 x, f32 y)
{
    constexpr f32 kLine = 18.0f;
    canvas.text(font, { x, y }, kText, 1, "%s", kCapitals);
    canvas.text(font, { x, y + kLine }, kText, 1, "%s", kSmall);
    canvas.text(font, { x, y + 2.0f * kLine }, kText, 1, "%s", kPunctuation);
    canvas.text(font, { x, y + 3.0f * kLine }, kAccent, 2, "Ember 60.0 FPS");
    return y + 3.0f * kLine + 36.0f;
}

} // namespace

class FontTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: font-test";
        config.width = 640;
        config.height = 448;
        config.user_folder = "font-test";
        config.show_stats = true;
        return config;
    }

    bool init() override { return true; }
    void update(const game::FrameInfo& /*frame*/) override {}

    void render(Renderer& renderer) override
    {
        renderer.set_clear_color(kBackground);
        const f32 width = static_cast<f32>(renderer.width());
        const f32 height = static_cast<f32>(renderer.height());
        const FontId font = renderer.debug_font();
        Canvas& canvas = renderer.canvas();

        busy_background(canvas, width, height / 2.0f, height);
        sample_text(canvas, font, 16.0f, 40.0f);
        sample_text(canvas, font, 16.0f, height / 2.0f + 16.0f);
    }

    void shutdown() override {}
};

EMBER_IMPL_GAME_MAIN(FontTest)
