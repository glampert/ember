// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: matrix.hpp
// Brief: Mat4 construction and products. Row-major with row vectors: v' = v * M, so a * b applies
//        a first and a chain reads model * view * projection (D-4). The product and the
//        transforms run on VU0 on the PS2 (backend.hpp).
//
// View and projection follow a right-handed view space looking down -z. perspective() maps to
// each platform's clip convention, "larger depth = closer" on both (D-39):
//   PS2: z/w = +1 at the near plane, -1 at the far plane (VCLIP's |w| test, GS GREATER_EQUAL);
//   PC:  z/w = 1 at near, 0 at far (reversed-Z for Vulkan, GREATER).
// NDC +y points down the screen on both (the GS's and Vulkan's origin is top-left). The GS
// guard band (the screen at +-width/4096) is the renderer's frame constant, not part of this.
// ================================================================================================
#pragma once

#include "ember/engine/math/backend.hpp"
#include "ember/engine/math/quat.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/types.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember
{

// a, then b.
EMBER_FORCEINLINE Mat4 operator*(const Mat4& a, const Mat4& b)
{
    return math::backend::multiply(a, b);
}

// v * m with all four components of v.
EMBER_FORCEINLINE Vec4 transform(const Vec4& v, const Mat4& m)
{
    return math::backend::transform(v, m);
}

// { p, 1 } * m, w included: a point into clip space.
EMBER_FORCEINLINE Vec4 project(const Vec3& p, const Mat4& m)
{
    return math::backend::project(p, m);
}

// A point through an affine matrix (w = 1; the result's w is dropped).
constexpr Vec3 transform_point(const Vec3& p, const Mat4& m)
{
    const Vec4* rows = m.rows;
    return Vec3{
        ((p.x * rows[0].x + p.y * rows[1].x) + p.z * rows[2].x) + rows[3].x,
        ((p.x * rows[0].y + p.y * rows[1].y) + p.z * rows[2].y) + rows[3].y,
        ((p.x * rows[0].z + p.y * rows[1].z) + p.z * rows[2].z) + rows[3].z,
    };
}

// A direction (w = 0): rotation and scale, no translation.
constexpr Vec3 transform_direction(const Vec3& d, const Mat4& m)
{
    const Vec4* rows = m.rows;
    return Vec3{
        (d.x * rows[0].x + d.y * rows[1].x) + d.z * rows[2].x,
        (d.x * rows[0].y + d.y * rows[1].y) + d.z * rows[2].y,
        (d.x * rows[0].z + d.y * rows[1].z) + d.z * rows[2].z,
    };
}

constexpr Mat4 translation(const Vec3& t)
{
    Mat4 result = Mat4::identity();
    result.rows[3] = Vec4{ t.x, t.y, t.z, 1.0f };
    return result;
}

constexpr Mat4 scaling(const Vec3& s)
{
    return Mat4{
        { { s.x, 0.0f, 0.0f, 0.0f }, { 0.0f, s.y, 0.0f, 0.0f }, { 0.0f, 0.0f, s.z, 0.0f }, { 0.0f, 0.0f, 0.0f, 1.0f } }
    };
}

// Counter-clockwise looking down the axis (right-handed): rotation_z turns +x towards +y.
Mat4 rotation_x(f32 radians);
Mat4 rotation_y(f32 radians);
Mat4 rotation_z(f32 radians);

// Scale, then rotate, then translate: the usual object-to-parent transform.
constexpr Mat4 trs(const Vec3& t, const Quat& r, const Vec3& s)
{
    Mat4 result = to_mat4(r);
    result.rows[0] = result.rows[0] * s.x;
    result.rows[1] = result.rows[1] * s.y;
    result.rows[2] = result.rows[2] * s.z;
    result.rows[3] = Vec4{ t.x, t.y, t.z, 1.0f };
    return result;
}

constexpr Mat4 transpose(const Mat4& m)
{
    const Vec4* r = m.rows;
    return Mat4{ { { r[0].x, r[1].x, r[2].x, r[3].x },
                   { r[0].y, r[1].y, r[2].y, r[3].y },
                   { r[0].z, r[1].z, r[2].z, r[3].z },
                   { r[0].w, r[1].w, r[2].w, r[3].w } } };
}

// The inverse of an affine matrix (last column 0, 0, 0, 1; any invertible 3x3 part, scale and
// shear included).
Mat4 inverse_affine(const Mat4& m);

// The view matrix of a camera at `eye` looking at `target` (right-handed: the camera looks down
// its -z, `up` picks its +y). The eye maps to the origin.
Mat4 look_at(const Vec3& eye, const Vec3& target, const Vec3& up);

// `fov_y` is the full vertical field of view in radians; `aspect` is width / height. See the
// header for the depth and y conventions.
Mat4 perspective(f32 fov_y, f32 aspect, f32 near_z, f32 far_z);

} // namespace ember
