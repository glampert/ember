// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: canvas_tests.cpp
// Brief: renderer::Canvas recording and the triangle batching helper used by the PS2 backend.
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
