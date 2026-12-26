// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: canvas_tests.cpp
// Brief: renderer::Canvas recording and the batching helpers the PS2 backend uses: whole-triangle
//        batches and sprites clipped to the canvas.
// ================================================================================================

#include "ember/engine/renderer/batching.hpp"
#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

namespace
{

// Static: a Canvas holds a frame's worth of vertices.
static renderer::Canvas s_canvas;

renderer::CanvasVertex make_vertex(f32 x, f32 y)
{
    return renderer::CanvasVertex{ { x, y }, Color::opaque(1, 2, 3) };
}

} // namespace

EMBER_TEST(Canvas, RecordsTrianglesInOrder)
{
    s_canvas.reset();

    const renderer::CanvasVertex first[] = { make_vertex(0.0f, 0.0f), make_vertex(1.0f, 0.0f),
                                             make_vertex(0.0f, 1.0f) };
    const renderer::CanvasVertex second[] = { make_vertex(5.0f, 5.0f), make_vertex(6.0f, 5.0f),
                                              make_vertex(5.0f, 6.0f) };
    s_canvas.triangles(first);
    s_canvas.triangles(second);

    const auto vertices = s_canvas.vertices();
    EMBER_REQUIRE(vertices.size() == 6);
    EMBER_CHECK_EQ(vertices[1].position.x, 1.0f);
    EMBER_CHECK_EQ(vertices[3].position.x, 5.0f);
    EMBER_CHECK_EQ(vertices[5].position.y, 6.0f);
    EMBER_CHECK(!s_canvas.overflowed());
}

EMBER_TEST(Canvas, ResetEmptiesTheFrame)
{
    const renderer::CanvasVertex triangle[] = { make_vertex(0.0f, 0.0f), make_vertex(1.0f, 0.0f),
                                                make_vertex(0.0f, 1.0f) };
    s_canvas.triangles(triangle);
    s_canvas.reset();

    EMBER_CHECK_EQ(s_canvas.vertices().size(), 0u);
    EMBER_CHECK(!s_canvas.overflowed());
}

EMBER_TEST(Canvas, OverflowDropsWholeTriangles)
{
    s_canvas.reset();

    const renderer::CanvasVertex triangle[] = { make_vertex(0.0f, 0.0f), make_vertex(1.0f, 0.0f),
                                                make_vertex(0.0f, 1.0f) };
    for (u32 i = 0; i < renderer::kMaxCanvasVertices / 3; ++i)
    {
        s_canvas.triangles(triangle);
    }
    EMBER_CHECK_EQ(s_canvas.vertices().size(), renderer::kMaxCanvasVertices);
    EMBER_CHECK(!s_canvas.overflowed());

    s_canvas.triangles(triangle); // One too many: dropped, with one warning.
    EMBER_CHECK_EQ(s_canvas.vertices().size(), renderer::kMaxCanvasVertices);
    EMBER_CHECK(s_canvas.overflowed());

    s_canvas.reset();
}

EMBER_TEST(Batching, SplitsIntoWholeTriangles)
{
    EMBER_CHECK_EQ(renderer::next_triangle_batch(9, 252), 9u);
    EMBER_CHECK_EQ(renderer::next_triangle_batch(300, 252), 252u);
    EMBER_CHECK_EQ(renderer::next_triangle_batch(300, 254), 252u); // Rounded down to whole triangles.
    EMBER_CHECK_EQ(renderer::next_triangle_batch(2, 252), 0u);
    EMBER_CHECK_EQ(renderer::next_triangle_batch(0, 252), 0u);
}

EMBER_TEST(Batching, CoversAListExactly)
{
    constexpr u32 kTotal = 3 * 200;
    constexpr u32 kMax = 254;

    u32 done = 0;
    u32 batches = 0;
    while (done < kTotal)
    {
        const u32 count = renderer::next_triangle_batch(kTotal - done, kMax);
        EMBER_REQUIRE(count > 0 && count % 3 == 0 && count <= kMax);
        done += count;
        ++batches;
    }

    EMBER_CHECK_EQ(done, kTotal);
    EMBER_CHECK_EQ(batches, 3u); // 252 + 252 + 96
}

EMBER_TEST(Batching, ClipSpriteLeavesAnOnscreenSpriteExactly)
{
    renderer::Rect dst{ 10.3f, 0.0f, 33.7f, 448.0f };
    renderer::Rect uv{ 0.25f, 1.0f, 7.5f, 3.0f };
    EMBER_REQUIRE(renderer::clip_sprite(dst, uv, 640.0f, 448.0f));
    EMBER_CHECK(dst.x == 10.3f && dst.y == 0.0f && dst.width == 33.7f && dst.height == 448.0f);
    EMBER_CHECK(uv.x == 0.25f && uv.y == 1.0f && uv.width == 7.5f && uv.height == 3.0f);
}

EMBER_TEST(Batching, ClipSpriteCutsTheTexelsInProportion)
{
    // 100 pixels over 10 texels from x -50: the left half is cut, and the bottom 20 of 40 lines.
    renderer::Rect dst{ -50.0f, 428.0f, 100.0f, 40.0f };
    renderer::Rect uv{ 0.0f, 8.0f, 10.0f, 4.0f };
    EMBER_REQUIRE(renderer::clip_sprite(dst, uv, 640.0f, 448.0f));
    EMBER_CHECK_NEAR(dst.x, 0.0f, 1e-5f);
    EMBER_CHECK_NEAR(dst.width, 50.0f, 1e-5f);
    EMBER_CHECK_NEAR(uv.x, 5.0f, 1e-5f);
    EMBER_CHECK_NEAR(uv.width, 5.0f, 1e-5f);
    EMBER_CHECK_NEAR(dst.y, 428.0f, 1e-5f);
    EMBER_CHECK_NEAR(dst.height, 20.0f, 1e-5f);
    EMBER_CHECK_NEAR(uv.y, 8.0f, 1e-5f);
    EMBER_CHECK_NEAR(uv.height, 2.0f, 1e-5f);

    // Drawn right to left (a mirrored sprite): its end keeps its texel.
    renderer::Rect mirrored{ 660.0f, 0.0f, -40.0f, 8.0f };
    renderer::Rect mirrored_uv{ 0.0f, 0.0f, 8.0f, 8.0f };
    EMBER_REQUIRE(renderer::clip_sprite(mirrored, mirrored_uv, 640.0f, 448.0f));
    EMBER_CHECK_NEAR(mirrored.x, 640.0f, 1e-5f);
    EMBER_CHECK_NEAR(mirrored.width, -20.0f, 1e-5f);
    EMBER_CHECK_NEAR(mirrored_uv.x, 4.0f, 1e-5f);
    EMBER_CHECK_NEAR(mirrored_uv.width, 4.0f, 1e-5f);
}

EMBER_TEST(Batching, ClipSpriteFitsAHugeSpriteToTheCanvas)
{
    // A glow projected just in front of the camera: millions of pixels across.
    renderer::Rect dst{ -3.0e6f, -1.0e6f, 6.0e6f, 2.0e6f };
    renderer::Rect uv{ 0.0f, 0.0f, 128.0f, 128.0f };
    EMBER_REQUIRE(renderer::clip_sprite(dst, uv, 640.0f, 448.0f));
    EMBER_CHECK_NEAR(dst.x, 0.0f, 1e-5f);
    EMBER_CHECK_NEAR(dst.width, 640.0f, 1e-3f);
    EMBER_CHECK_NEAR(dst.y, 0.0f, 1e-5f);
    EMBER_CHECK_NEAR(dst.height, 448.0f, 1e-3f);
    EMBER_CHECK_NEAR(uv.x, 64.0f, 1e-2f);
    EMBER_CHECK_NEAR(uv.y, 64.0f, 1e-2f);
    EMBER_CHECK(uv.width > 0.0f && uv.width < 0.1f);
}

EMBER_TEST(Batching, ClipSpriteDropsWhatDoesNotShow)
{
    const auto shows = [](renderer::Rect dst)
    {
        renderer::Rect uv{ 0.0f, 0.0f, 1.0f, 1.0f };
        return renderer::clip_sprite(dst, uv, 640.0f, 448.0f);
    };
    EMBER_CHECK(!shows({ 1.0e7f, 0.0f, 64.0f, 8.0f }));
    EMBER_CHECK(!shows({ -64.0f, 0.0f, 64.0f, 8.0f })); // ends on the canvas's left edge
    EMBER_CHECK(!shows({ 640.0f, 0.0f, 8.0f, 8.0f }));
    EMBER_CHECK(!shows({ 0.0f, 448.0f, 8.0f, 8.0f }));
    EMBER_CHECK(!shows({ 0.0f, -1.0e9f, 8.0f, 8.0f }));
    EMBER_CHECK(!shows({ 10.0f, 10.0f, 0.0f, 8.0f })); // empty
    EMBER_CHECK(shows({ -64.0f, 0.0f, 65.0f, 8.0f }));
}
