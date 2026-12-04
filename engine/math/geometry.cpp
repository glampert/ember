// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: geometry.cpp
// Brief: The out-of-line geometry functions: transform_aabb and extract_frustum.
// ================================================================================================

#include "ember/engine/math/geometry.hpp"

#include "ember/engine/math/matrix.hpp"

namespace ember
{

Aabb transform_aabb(const Aabb& box, const Mat4& m)
{
    Vec3 low = xyz(m.rows[3]);
    Vec3 high = low;

    for (u32 row = 0; row < 3; ++row)
    {
        for (u32 column = 0; column < 3; ++column)
        {
            const f32 a = m.rows[row][column] * box.min[row];
            const f32 b = m.rows[row][column] * box.max[row];
            low[column] += math::min(a, b);
            high[column] += math::max(a, b);
        }
    }

    return Aabb{ low, high };
}

Frustum extract_frustum(const Mat4& view_projection)
{
    // clip = v * M, so clip component j is v dotted with column j of M.
    const Mat4 columns = transpose(view_projection);
    const Vec4& x = columns.rows[0];
    const Vec4& y = columns.rows[1];
    const Vec4& z = columns.rows[2];
    const Vec4& w = columns.rows[3];

    Vec4 planes[kFrustumPlaneCount];
    planes[static_cast<u32>(FrustumPlane::Left)] = w + x;   // x >= -w
    planes[static_cast<u32>(FrustumPlane::Right)] = w - x;  // x <= w
    planes[static_cast<u32>(FrustumPlane::Bottom)] = w + y; // y >= -w
    planes[static_cast<u32>(FrustumPlane::Top)] = w - y;    // y <= w
    planes[static_cast<u32>(FrustumPlane::Near)] = w - z;   // z <= w: near is z/w = 1 on both
#if EMBER_PLATFORM_PS2
    planes[static_cast<u32>(FrustumPlane::Far)] = w + z; // z >= -w: far is z/w = -1
#else                                                    // EMBER_PLATFORM_PS2
    planes[static_cast<u32>(FrustumPlane::Far)] = z; // z >= 0: far is z/w = 0
#endif                                                   // EMBER_PLATFORM_PS2

    // Padding planes 6 and 7 always pass: zero normal, d = 1.
    Frustum frustum{ { { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f } },
                     { { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f } },
                     { { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f } },
                     { { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 1.0f } } };

    for (u32 i = 0; i < kFrustumPlaneCount; ++i)
    {
        const Vec4& plane = planes[i];
        const f32 scale = math::rsqrt(dot(xyz(plane), xyz(plane)));
        EMBER_ASSERT_FINITE(scale);

        const u32 group = i / 4;
        const u32 lane = i % 4;
        frustum.nx[group][lane] = plane.x * scale;
        frustum.ny[group][lane] = plane.y * scale;
        frustum.nz[group][lane] = plane.z * scale;
        frustum.d[group][lane] = plane.w * scale;
    }

    return frustum;
}

} // namespace ember
