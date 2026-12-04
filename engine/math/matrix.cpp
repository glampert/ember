// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: matrix.cpp
// Brief: The out-of-line Mat4 builders: rotations, inverse_affine, look_at, perspective.
//
// Derived from doom3-bfg-ps2 src/ps2/math/vec_mat.cpp (rotations, look_at). perspective() now
// leaves the GS guard band to the renderer and maps depth per platform (D-39).
// ================================================================================================

#include "ember/engine/math/matrix.hpp"

namespace ember
{

Mat4 rotation_x(f32 radians)
{
    f32 s;
    f32 c;
    math::sincos(radians, &s, &c);

    Mat4 result = Mat4::identity();
    result.rows[1].y = c;
    result.rows[1].z = s;
    result.rows[2].y = -s;
    result.rows[2].z = c;
    return result;
}

Mat4 rotation_y(f32 radians)
{
    f32 s;
    f32 c;
    math::sincos(radians, &s, &c);

    Mat4 result = Mat4::identity();
    result.rows[0].x = c;
    result.rows[0].z = -s;
    result.rows[2].x = s;
    result.rows[2].z = c;
    return result;
}

Mat4 rotation_z(f32 radians)
{
    f32 s;
    f32 c;
    math::sincos(radians, &s, &c);

    Mat4 result = Mat4::identity();
    result.rows[0].x = c;
    result.rows[0].y = s;
    result.rows[1].x = -s;
    result.rows[1].y = c;
    return result;
}

Mat4 inverse_affine(const Mat4& m)
{
    const Vec3 a = xyz(m.rows[0]);
    const Vec3 b = xyz(m.rows[1]);
    const Vec3 c = xyz(m.rows[2]);

    // The 3x3 inverse is the transposed cofactor matrix over the determinant; with the rows as
    // a, b and c, its columns are b x c, c x a and a x b.
    const Vec3 bc = cross(b, c);
    const Vec3 ca = cross(c, a);
    const Vec3 ab = cross(a, b);
    const f32 determinant = dot(a, bc);
    EMBER_ASSERT_MSG(determinant != 0.0f, "inverse_affine of a singular matrix");

    const f32 inverse_det = 1.0f / determinant;
    Mat4 result{ { { bc.x * inverse_det, ca.x * inverse_det, ab.x * inverse_det, 0.0f },
                   { bc.y * inverse_det, ca.y * inverse_det, ab.y * inverse_det, 0.0f },
                   { bc.z * inverse_det, ca.z * inverse_det, ab.z * inverse_det, 0.0f },
                   { 0.0f, 0.0f, 0.0f, 1.0f } } };

    // The translation becomes -t * A^-1.
    const Vec3 t = transform_direction(-xyz(m.rows[3]), result);
    result.rows[3] = Vec4{ t.x, t.y, t.z, 1.0f };

    EMBER_ASSERT_FINITE(inverse_det);
    return result;
}

Mat4 look_at(const Vec3& eye, const Vec3& target, const Vec3& up)
{
    // z points from the target back to the eye, so the camera looks down its -z.
    const Vec3 z = normalize(eye - target);
    const Vec3 x = normalize(cross(up, z));
    const Vec3 y = cross(z, x);

    return Mat4{ { { x.x, y.x, z.x, 0.0f },
                   { x.y, y.y, z.y, 0.0f },
                   { x.z, y.z, z.z, 0.0f },
                   { -dot(x, eye), -dot(y, eye), -dot(z, eye), 1.0f } } };
}

Mat4 perspective(f32 fov_y, f32 aspect, f32 near_z, f32 far_z)
{
    EMBER_ASSERT_MSG(near_z > 0.0f && far_z > near_z, "perspective needs 0 < near < far");
    EMBER_ASSERT_MSG(aspect > 0.0f, "perspective needs a positive aspect ratio");

    f32 s;
    f32 c;
    math::sincos(fov_y * 0.5f, &s, &c);
    const f32 focal = c / s; // cot(fov_y / 2)

    // clip.w = -z (view space looks down -z); clip.z = z * a + b, solved for the depth range.
    const f32 range = far_z - near_z;
#if EMBER_PLATFORM_PS2
    const f32 a = (far_z + near_z) / range; // +1 at near, -1 at far
    const f32 b = (2.0f * far_z * near_z) / range;
#else  // EMBER_PLATFORM_PS2
    const f32 a = near_z / range; // 1 at near, 0 at far
    const f32 b = (far_z * near_z) / range;
#endif // EMBER_PLATFORM_PS2

    EMBER_ASSERT_FINITE(focal);
    return Mat4{ { { focal / aspect, 0.0f, 0.0f, 0.0f },
                   { 0.0f, -focal, 0.0f, 0.0f }, // NDC +y is down the screen
                   { 0.0f, 0.0f, a, -1.0f },
                   { 0.0f, 0.0f, b, 0.0f } } };
}

} // namespace ember
