// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vu0_tests.cpp
// Brief: Every VU0 routine (engine/ps2/math/vu0.hpp) against its scalar reference
//        (engine/math/reference.hpp) on seeded random inputs. PS2 only: the PC runs the reference
//        itself.
//
// The reference performs VU0's operations in VU0's order, but the two units need not round each
// one alike: both truncate, yet the EE's multipliers are not exact IEEE truncation, and PCSX2
// models the FPU's and VU0's differently. So the arithmetic routines are compared in ulps of the
// sum of their terms' magnitudes (one ulp of the largest partial result per operation at most),
// and the tests log the worst error and how many results were bit-identical. The verdicts (back
// faces, frustum) must agree exactly on these inputs. These tests run after any edit to an asm
// block or its constraints (vu-microprograms.md), in PCSX2 and, for a milestone gate, on hardware;
// the hardware's worst errors go into docs/architecture/core.md §5.
// ================================================================================================

#include "ember/engine/tests/unit/math/math_test_support.hpp"

#if EMBER_PLATFORM_PS2

    #include "ember/engine/log.hpp"

    #include <cstring>

using namespace ember;
using math_tests::Random;

namespace
{

constexpr u32 kIterations = 2000;

// The tolerance, in ulps of the terms' total magnitude: a 4-term sum rounds 7 times.
constexpr f32 kMaxScaledError = 4.0f; // PCSX2 measured 2.1 (multiply)

// Tracks the worst scaled error over a test and how many results matched exactly.
class Comparison final
{
public:
    explicit Comparison(const char* name)
        : m_name{ name }
    {
    }

    // `magnitude` is the sum of the absolute values of the terms that made `expected`.
    void add(f32 actual, f32 expected, f32 magnitude)
    {
        ++m_count;

        if (math::bits_of(actual) == math::bits_of(expected))
        {
            ++m_identical;
            return;
        }

        const f32 ulp = magnitude * 1.1920929e-7f; // 2^-23
        const f32 error = ulp > 0.0f ? math::abs(actual - expected) / ulp : math::kFloatMax;
        m_worst = math::max(m_worst, error);
    }

    void add(const Vec4& actual, const Vec4& expected, const Vec4& magnitude)
    {
        for (u32 i = 0; i < 4; ++i)
        {
            add(actual[i], expected[i], magnitude[i]);
        }
    }

    bool report(test::Context& ember_ctx) const
    {
        // Tenths of an ulp, without %f.
        const u32 tenths = static_cast<u32>(m_worst * 10.0f);
        log::info(log::Channel::Test, "vu0 %s: %u of %u results bit-identical, worst %u.%u ulps of the terms", m_name,
                  m_identical, m_count, tenths / 10, tenths % 10);
        return EMBER_CHECK(m_worst <= kMaxScaledError);
    }

private:
    const char* m_name;
    u32 m_count = 0;
    u32 m_identical = 0;
    f32 m_worst = 0.0f;
};

// The magnitude of each component of v * m: sum over k of |v[k] * m[k][j]|.
Vec4 transform_magnitude(const Vec4& v, const Mat4& m)
{
    Vec4 result{ 0.0f, 0.0f, 0.0f, 0.0f };
    for (u32 j = 0; j < 4; ++j)
    {
        for (u32 k = 0; k < 4; ++k)
        {
            result[j] += math::abs(v[k] * m.rows[k][j]);
        }
    }
    return result;
}

} // namespace

EMBER_TEST(Vu0, Multiply)
{
    Random random{ 0x5001u };
    Comparison comparison{ "multiply" };

    for (u32 i = 0; i < kIterations; ++i)
    {
        const Mat4 a = random.mat4(-100.0f, 100.0f);
        const Mat4 b = random.mat4(-100.0f, 100.0f);
        const Mat4 vu0_result = math::vu0::multiply(a, b);
        const Mat4 reference_result = math::reference::multiply(a, b);

        for (u32 row = 0; row < 4; ++row)
        {
            comparison.add(vu0_result.rows[row], reference_result.rows[row], transform_magnitude(a.rows[row], b));
        }
    }

    comparison.report(ember_ctx);
}

EMBER_TEST(Vu0, Transforms)
{
    Random random{ 0x5002u };
    Comparison transforms{ "transform" };
    Comparison projections{ "project" };

    for (u32 i = 0; i < kIterations; ++i)
    {
        const Mat4 m = random.mat4(-100.0f, 100.0f);
        const Vec4 v = random.vec4(-1000.0f, 1000.0f);
        const Vec3 p = random.vec3(-1000.0f, 1000.0f);
        transforms.add(math::vu0::transform(v, m), math::reference::transform(v, m), transform_magnitude(v, m));
        projections.add(math::vu0::project(p, m), math::reference::project(p, m),
                        transform_magnitude(to_vec4(p, 1.0f), m));
    }

    transforms.report(ember_ctx);
    projections.report(ember_ctx);
}

EMBER_TEST(Vu0, Lerps)
{
    Random random{ 0x5003u };
    Comparison comparison{ "lerp" };
    u32 alias_differences = 0;

    for (u32 i = 0; i < kIterations; ++i)
    {
        const Vec4 a = random.vec4(-1000.0f, 1000.0f);
        const Vec4 b = random.vec4(-1000.0f, 1000.0f);
        const f32 t = random.uniform(-0.5f, 1.5f);

        // (b - a) * t + a: the terms are bounded by |a| + 2 |b - a|.
        Vec4 magnitude;
        for (u32 k = 0; k < 4; ++k)
        {
            magnitude[k] = math::abs(a[k]) + 2.0f * math::abs(b[k] - a[k]);
        }

        Vec4 vu0_result;
        Vec4 reference_result;
        math::vu0::lerp_to(&vu0_result, a, b, t);
        math::reference::lerp_to(&reference_result, a, b, t);
        comparison.add(vu0_result, reference_result, magnitude);

        // In place, the output aliasing an input, gives the same bits as out of place.
        Vec4 in_place = a;
        math::vu0::lerp_to(&in_place, in_place, b, t);
        alias_differences += std::memcmp(&in_place, &vu0_result, sizeof(Vec4)) == 0 ? 0u : 1u;

        const Vec3 packed = math::vu0::lerp(xyz(a), xyz(b), t);
        comparison.add(to_vec4(packed, vu0_result.w), vu0_result, magnitude); // Same unit, same bits.
    }

    comparison.report(ember_ctx);
    EMBER_CHECK_EQ(alias_differences, 0u);
}

EMBER_TEST(Vu0, BackFaces)
{
    Random random{ 0x5004u };
    u32 differences = 0;
    u32 culled = 0;

    for (u32 i = 0; i < kIterations; ++i)
    {
        const Vec4 eye = random.vec4(-50.0f, 50.0f);
        const Vec4 v0 = random.vec4(-50.0f, 50.0f);
        const Vec4 v1 = random.vec4(-50.0f, 50.0f);
        const Vec4 v2 = random.vec4(-50.0f, 50.0f);
        const bool vu0_result = math::vu0::cull_back_facing(eye, v0, v1, v2);
        differences += vu0_result == math::reference::cull_back_facing(eye, v0, v1, v2) ? 0u : 1u;
        culled += vu0_result ? 1u : 0u;
    }

    EMBER_CHECK_EQ(differences, 0u);
    EMBER_CHECK(culled > kIterations / 4 && culled < kIterations * 3 / 4); // Both verdicts were exercised.
}

EMBER_TEST(Vu0, FrustumCull)
{
    Random random{ 0x5005u };
    u32 differences = 0;
    u32 culled = 0;

    for (u32 i = 0; i < kIterations; ++i)
    {
        const Mat4 view = look_at(random.vec3(-20.0f, 20.0f), random.vec3(-5.0f, 5.0f), Vec3{ 0.0f, 1.0f, 0.0f });
        const Frustum frustum = extract_frustum(view * perspective(random.uniform(0.5f, 2.0f), 1.5f, 0.5f, 60.0f));
        const Vec4 center = to_vec4(random.vec3(-80.0f, 80.0f), 0.0f);
        const Vec4 extents = to_vec4(random.vec3(0.0f, 10.0f), 0.0f);
        const bool vu0_result = math::vu0::frustum_cull(frustum, center, extents);
        differences += vu0_result == math::reference::frustum_cull(frustum, center, extents) ? 0u : 1u;
        culled += vu0_result ? 1u : 0u;
    }

    EMBER_CHECK_EQ(differences, 0u);
    EMBER_CHECK(culled > kIterations / 10 && culled < kIterations * 9 / 10);
}

#endif // EMBER_PLATFORM_PS2
