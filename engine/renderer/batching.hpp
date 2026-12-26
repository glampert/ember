// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: batching.hpp
// Brief: Pure helpers the backends share with the host unit tests: splitting triangle lists into
//        batches, clipping sprites to the canvas.
// ================================================================================================
#pragma once

#include "ember/engine/renderer/types.hpp"
#include "ember/engine/types.hpp"

namespace ember::renderer
{

// The vertex count of the next batch of a triangle list: at most max_vertices, rounded down to
// whole triangles. Returns 0 when no whole triangle remains or fits.
constexpr u32 next_triangle_batch(u32 remaining_vertices, u32 max_vertices)
{
    const u32 limit = remaining_vertices < max_vertices ? remaining_vertices : max_vertices;
    return limit - (limit % 3);
}

namespace detail
{

// One axis of clip_sprite: the span [pos, pos + size] (either way round) cut to [0, limit], its
// texture span cut in proportion. A span already inside is left exactly as it was.
constexpr bool clip_sprite_axis(f32& pos, f32& size, f32& uv_pos, f32& uv_size, f32 limit)
{
    const f32 a = pos;
    const f32 b = pos + size;
    const f32 lo = a < b ? a : b;
    const f32 hi = a < b ? b : a;
    if (size == 0.0f || hi <= 0.0f || lo >= limit)
    {
        return false;
    }
    if (lo >= 0.0f && hi <= limit)
    {
        return true;
    }

    const auto clamp = [limit](f32 v)
    {
        return v < 0.0f ? 0.0f : (v > limit ? limit : v);
    };
    const f32 ca = clamp(a);
    const f32 cb = clamp(b);
    const f32 ta = (ca - a) / size;
    const f32 tb = (cb - a) / size;
    const f32 ua = uv_pos + uv_size * ta;
    const f32 ub = uv_pos + uv_size * tb;

    pos = ca;
    size = cb - ca;
    uv_pos = ua;
    uv_size = ub - ua;
    return true;
}

} // namespace detail

// A sprite's rectangle cut to the canvas, [0, width] x [0, height] in canvas pixels, its texel
// rectangle cut in proportion, so what shows is unchanged: false when none of it is on the canvas
// (or it is empty). The PS2 needs it because the GS window holds coordinates only up to 4096
// pixels: a sprite far off the screen (a projected glow near the camera) would not fit its
// registers. A sprite already on the canvas comes back exactly as it was.
constexpr bool clip_sprite(Rect& dst, Rect& uv, f32 width, f32 height)
{
    return detail::clip_sprite_axis(dst.x, dst.width, uv.x, uv.width, width) &&
           detail::clip_sprite_axis(dst.y, dst.height, uv.y, uv.height, height);
}

} // namespace ember::renderer
