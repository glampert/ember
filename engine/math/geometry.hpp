// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: geometry.hpp
// Brief: Bounds, planes and visibility tests: Aabb, Sphere, Plane, Frustum, the frustum culls and
//        the back-face test. The box cull and the back-face test run on VU0 on the PS2.
//
// Planes face inwards: dot(normal, p) + d >= 0 is in front. A frustum comes from a
// view-projection matrix in the platform's clip convention (matrix.hpp, D-39).
// ================================================================================================
#pragma once

#include "ember/engine/math/backend.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/types.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember
{

// ------------------------------------------------------------------------------------------------
// Aabb
// ------------------------------------------------------------------------------------------------

constexpr void expand(Aabb* box, const Vec3& point)
{
    box->min = min(box->min, point);
    box->max = max(box->max, point);
}

constexpr Aabb merge(const Aabb& a, const Aabb& b)
{
    return Aabb{ min(a.min, b.min), max(a.max, b.max) };
}

constexpr Vec3 center(const Aabb& box)
{
    return (box.min + box.max) * 0.5f;
}

// Half the size along each axis.
constexpr Vec3 extents(const Aabb& box)
{
    return (box.max - box.min) * 0.5f;
}

// Boundaries count as inside.
constexpr bool contains(const Aabb& box, const Vec3& point)
{
    return point.x >= box.min.x && point.x <= box.max.x && point.y >= box.min.y && point.y <= box.max.y &&
           point.z >= box.min.z && point.z <= box.max.z;
}

constexpr bool overlaps(const Aabb& a, const Aabb& b)
{
    return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y && a.min.z <= b.max.z &&
           a.max.z >= b.min.z;
}

// The box around the transformed box (Arvo's method: per axis, the extremes of each row's
// contribution). Exact for translations and axis-aligned scales, conservative under rotation.
Aabb transform_aabb(const Aabb& box, const Mat4& m);

// ------------------------------------------------------------------------------------------------
// Sphere
// ------------------------------------------------------------------------------------------------

constexpr bool contains(const Sphere& sphere, const Vec3& point)
{
    return length_squared(point - sphere.center) <= sphere.radius * sphere.radius;
}

constexpr bool overlaps(const Sphere& a, const Sphere& b)
{
    const f32 reach = a.radius + b.radius;
    return length_squared(a.center - b.center) <= reach * reach;
}

// ------------------------------------------------------------------------------------------------
// Plane
// ------------------------------------------------------------------------------------------------

constexpr f32 signed_distance(const Plane& plane, const Vec3& point)
{
    return dot(plane.normal, point) + plane.d;
}

// The plane through `point` facing along `normal` (normalized here).
EMBER_FORCEINLINE Plane plane_from_point_normal(const Vec3& point, const Vec3& normal)
{
    const Vec3 n = normalize(normal);
    return Plane{ n, -dot(n, point) };
}

// The plane through three points, facing the side from which they wind counter-clockwise.
EMBER_FORCEINLINE Plane plane_from_points(const Vec3& a, const Vec3& b, const Vec3& c)
{
    return plane_from_point_normal(a, cross(b - a, c - a));
}

// ------------------------------------------------------------------------------------------------
// Frustum
// ------------------------------------------------------------------------------------------------

enum class FrustumPlane : u32
{
    Left,
    Right,
    Bottom,
    Top,
    Near,
    Far,
};

constexpr u32 kFrustumPlaneCount = 6;

// The view volume of a view-projection matrix (Gribb and Hartmann), with unit normals facing
// inwards. "Bottom" and "Top" are clip space's -y and +y; NDC +y points down the screen.
Frustum extract_frustum(const Mat4& view_projection);

constexpr Plane frustum_plane(const Frustum& frustum, FrustumPlane which)
{
    const u32 index = static_cast<u32>(which);
    const u32 group = index / 4;
    const u32 lane = index % 4;
    return Plane{ { frustum.nx[group][lane], frustum.ny[group][lane], frustum.nz[group][lane] },
                  frustum.d[group][lane] };
}

// True when the box is entirely outside (behind one plane): cull it. Exact for the planes, so a
// box straddling two planes near a corner can survive while being outside the volume.
EMBER_FORCEINLINE bool frustum_cull(const Frustum& frustum, const Aabb& box)
{
    const Vec3 c = center(box);
    const Vec3 e = extents(box);
    return math::backend::frustum_cull(frustum, to_vec4(c, 0.0f), to_vec4(e, 0.0f));
}

// True when the sphere is entirely outside.
inline bool frustum_cull(const Frustum& frustum, const Sphere& sphere)
{
    for (u32 i = 0; i < kFrustumPlaneCount; ++i)
    {
        if (signed_distance(frustum_plane(frustum, static_cast<FrustumPlane>(i)), sphere.center) < -sphere.radius)
        {
            return true;
        }
    }

    return false;
}

// ------------------------------------------------------------------------------------------------
// Back faces
// ------------------------------------------------------------------------------------------------

// True when the triangle faces away from `eye` and can be dropped: dot(v0 - eye,
// cross(v1 - v0, v2 - v0)) <= 0. A triangle winding CLOCKWISE as seen from the eye is the front
// face (the convention of the data doom3-bfg-ps2 and quake2-ps2 drew); reverse the winding for the
// other one. All four points must be in one space (for a transformed model, the eye in model
// space). w is ignored.
EMBER_FORCEINLINE bool cull_back_facing(const Vec4& eye, const Vec4& v0, const Vec4& v1, const Vec4& v2)
{
    return math::backend::cull_back_facing(eye, v0, v1, v2);
}

} // namespace ember
