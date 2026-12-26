// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vu_programs_tests.cpp
// Brief: The engine's VU1 programs run on VU1 (PS2 only): each test brings up a GS device, the
//        display list's frames and the program manager, sends one chain, waits for it, then reads
//        VU1 data memory (0x1100C000) or VRAM back.
//
//        - StaticLit: a triangle inside the guard band is projected as the EE projects it; one
//          behind the eye sends nothing; one across the near plane and one across the guard band
//          come out as the fan an EE copy of the clipper's algorithm gives, every corner inside the
//          band; and the guard band one draws where it should (VRAM probes).
//        - Displace: a patch sent as strips (ADC on each strip's first two vertices) and as triangles
//          is the reference's points, projected; a finest patch fills windows in turn; a patch
//          across the near plane comes out as the clipper's fans of its two triangles.
//        - CanvasTriangles: two batches back to back with no FLUSH land in the two double-buffer
//          halves, each mapped by the frame's canvas mapping.
//        - Passthrough: a SPRITE in an A+D packet reaches the GS (VRAM probes).
// ================================================================================================

#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2

    #include "ember/engine/math/matrix.hpp"
    #include "ember/engine/mem/mem.hpp"
    #include "ember/engine/ps2/gfx/dma/frames.hpp"
    #include "ember/engine/ps2/gfx/gs/device.hpp"
    #include "ember/engine/ps2/gfx/gs/gif.hpp"
    #include "ember/engine/ps2/gfx/gs/registers.hpp"
    #include "ember/engine/ps2/gfx/vif/vif.hpp"
    #include "ember/engine/ps2/gfx/vu/displace.hpp"
    #include "ember/engine/ps2/gfx/vu/frame_constants.hpp"
    #include "ember/engine/ps2/gfx/vu/layout.hpp"
    #include "ember/engine/ps2/gfx/vu/programs.hpp"
    #include "ember/engine/ps2/gfx/vu/static_lit.hpp"
    #include "ember/engine/ps2/sys/sync.hpp"
    #include "ember/engine/renderer/displacement.hpp"
    #include "ember/engine/renderer/lighting.hpp"
    #include "ember/engine/tests/unit/renderer/displacement_fixture.hpp"

    #include <bit>
    #include <cstring>

    #include "vu/canvas_triangles.vusl.hpp"

using namespace ember;
using namespace ember::gfx;

namespace
{

// ---- The rig: a device, frames and the programs, for one chain ---------------------------------

constexpr u32 kFrameStateQwords = 48;

struct Rig
{
    gs::Device device;
    dma::Frames frames;
    vu::ProgramManager programs;
    vu::FrameConstants frame;
    bool ok = false;

    Rig()
    {
        gs::DisplayMode mode;
        mode.standard = gs::Standard::Ntsc;
        ok = device.init(mode) && frames.init(64 * 1024) && vu::init_programs(programs);

        vu::init_frame_constants(frame);
        vu::set_canvas_mapping(frame, { 1.0f, 1.0f },
                               { static_cast<f32>(device.origin_x()), static_cast<f32>(device.origin_y()) });
    }

    ~Rig()
    {
        frames.shutdown();
        programs.shutdown();
        device.shutdown();
    }

    // A chain's opening: the drawing environment, a black clear, the frame constants.
    dma::DisplayList& begin()
    {
        frames.begin_frame();
        dma::DisplayList& list = frames.list();

        gs::GifWriter writer = list.begin_direct(kFrameStateQwords);
        writer.begin_ad();
        device.write_frame_state(writer, gs::Target::Draw);
        device.write_clear(writer, Color::opaque(0, 0, 0));
        writer.end_ad();
        list.end_direct(writer);

        vu::write_frame_constants(list, frame);
        return list;
    }

    void send()
    {
        frames.kick();
        frames.wait_idle();
    }
};

// ---- VU1 data memory, read by the EE while VU1 is idle -----------------------------------------

u32 vu1_word(u32 qword, u32 lane)
{
    const volatile u32* const memory = reinterpret_cast<const volatile u32*>(0x1100C000u);
    return memory[qword * 4 + lane];
}

f32 vu1_float(u32 qword, u32 lane)
{
    return std::bit_cast<f32>(vu1_word(qword, lane));
}

s32 vu1_int(u32 qword, u32 lane)
{
    return static_cast<s32>(vu1_word(qword, lane));
}

// An int16 lane: VU1's integer stores write 16 bits, zero-extended into the word.
s32 vu1_int16(u32 qword, u32 lane)
{
    return static_cast<s16>(vu1_word(qword, lane) & 0xFFFFu);
}

// ---- StaticLit's input and the EE reference ---------------------------------------------------

struct TestVertex
{
    Vec3 pos;
    f32 s = 0.0f;
    f32 t = 0.0f;
    Color color = Color::opaque(255, 255, 255);
    Vec3 normal = { 0.0f, 0.0f, 1.0f };
};

// A draw header lit to exactly 1.0 (ground 1, nothing else) with a material scale of 1, so every
// vertex keeps its colour, and one opaque untextured pass: the program's projection and clipping
// as StaticTest's were. `add_passes` more passes add the colour again (FIX 128), depth equal.
void unlit_header(const Rig& rig, vu::StaticLitDraw& draw, u32 add_passes = 0)
{
    renderer::ModelLights lights;
    lights.up = { 0.0f, 1.0f, 0.0f };
    lights.ground = { 1.0f, 1.0f, 1.0f };
    vu::set_static_lit_draw(draw, rig.frame.view_projection, lights, { 1.0f, 1.0f, 1.0f, 1.0f });

    vu::StaticLitPassRegisters pass;
    pass.alpha = vu::static_lit_alpha(renderer::PassBlend::Opaque, 128);
    pass.test = gs::test({ .depth = gs::ZTest::GEqual });
    pass.zbuf = rig.device.depth_register(true);
    pass.prim = vu::static_lit_prim(false, renderer::PassBlend::Opaque);
    vu::set_static_lit_pass(draw, 0, pass);

    for (u32 i = 0; i < add_passes; ++i)
    {
        pass.alpha = vu::static_lit_alpha(renderer::PassBlend::Add, 128);
        pass.zbuf = rig.device.depth_register(false);
        pass.prim = vu::static_lit_prim(false, renderer::PassBlend::Add);
        vu::set_static_lit_pass(draw, 1 + i, pass);
    }
}

// A batch of whole triangles behind `draw`: the header and the batch unpacked at TOPS, then MSCAL
// at the program's entry.
void draw_static(dma::DisplayList& list, u32 entry, const vu::StaticLitDraw& draw, const TestVertex* vertices,
                 u32 count)
{
    const std::span<Qword> header =
        list.unpack(vif::UnpackFormat::V4_32, vu::kStaticLitDrawQwords, 0, vif::kNop, vif::UnpackAddress::AddTops);
    std::memcpy(static_cast<void*>(header.data()), &draw, sizeof(draw));

    const u32 qwords = vu::kStaticLitCountQwords + count * vu::kStaticLitVertexQwords;
    const std::span<Qword> out =
        list.unpack(vif::UnpackFormat::V4_32, qwords, vu::kStaticLitDrawQwords, vif::kNop, vif::UnpackAddress::AddTops);
    std::memset(static_cast<void*>(out.data()), 0, out.size_bytes());
    out[0].sw[3] = count;

    for (u32 i = 0; i < count; ++i)
    {
        const TestVertex& v = vertices[i];
        vu::StaticLitVertex vertex;
        vertex.position = { v.pos.x, v.pos.y, v.pos.z, 1.0f };
        vertex.normal = { v.normal.x, v.normal.y, v.normal.z, 0.0f };
        vertex.color = { static_cast<f32>(v.color.r), static_cast<f32>(v.color.g), static_cast<f32>(v.color.b),
                         static_cast<f32>(v.color.a) };
        vertex.st = { v.s, v.t, 0.0f, 0.0f };
        std::memcpy(static_cast<void*>(&out[vu::kStaticLitCountQwords + i * vu::kStaticLitVertexQwords]), &vertex,
                    sizeof(vertex));
    }

    list.mscal(entry);
}

Mat4 test_view_projection()
{
    // 90 degrees vertically, near 1, far 100, the camera at the origin looking down -z.
    return perspective(1.57079632f, 640.0f / 448.0f, 1.0f, 100.0f);
}

// A clipper corner: the clip position, the colour, ST and 1 times w (clipper.vusl's seed_corner).
struct Corner
{
    Vec4 pos;
    Vec4 col;
    Vec4 uv;
};

Corner lerp(const Corner& a, const Corner& b, f32 t)
{
    const auto mix = [t](const Vec4& x, const Vec4& y)
    {
        return Vec4{ x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t };
    };
    return { mix(a.pos, b.pos), mix(a.col, b.col), mix(a.uv, b.uv) };
}

enum class Axis
{
    X,
    Y,
    Z
};

f32 distance(const vu::FrameConstants& frame, const Vec4& pos, Axis axis, f32 sign)
{
    const f32 coordinate = axis == Axis::X   ? pos.x * frame.clip_scale[0]
                           : axis == Axis::Y ? pos.y * frame.clip_scale[1]
                                             : pos.z * frame.clip_scale[2];
    return (pos.w * frame.clip_shrink - coordinate * sign) * frame.clip_distance;
}

// One Sutherland-Hodgman pass as the clipper runs it: a corner is kept above -1/16, an edge cut
// when the product of its distances is -1/16 or less.
u32 clip_pass(const vu::FrameConstants& frame, const Corner* in, u32 count, Corner* out, Axis axis, f32 sign)
{
    u32 kept = 0;
    for (u32 i = 0; i < count; ++i)
    {
        const Corner& cur = in[i];
        const Corner& nxt = in[(i + 1) % count];
        const f32 d_cur = distance(frame, cur.pos, axis, sign);
        const f32 d_nxt = distance(frame, nxt.pos, axis, sign);

        if (d_cur + 0.0625f > 0.0f)
        {
            out[kept++] = cur;
        }
        if (!(d_cur * d_nxt + 0.0625f > 0.0f))
        {
            out[kept++] = lerp(cur, nxt, d_cur / (d_cur - d_nxt));
        }
    }
    return kept >= 3 ? kept : 0;
}

// A window vertex as the program writes it: STQ, RGBA bytes, XYZ2 with ADC.
struct GsVertex
{
    f32 stq[3];
    s32 rgba[4];
    s32 xyz[3];
    bool adc;
};

GsVertex project(const vu::FrameConstants& frame, const Corner& corner)
{
    GsVertex out{};
    const f32 q = 1.0f / corner.pos.w;
    const f32 clip[3] = { corner.pos.x, corner.pos.y, corner.pos.z };
    for (u32 i = 0; i < 3; ++i)
    {
        out.xyz[i] = static_cast<s32>((frame.gs_offset[i] + clip[i] * q * frame.gs_scale[i]) * 16.0f);
    }
    out.stq[0] = corner.uv.x * q;
    out.stq[1] = corner.uv.y * q;
    out.stq[2] = corner.uv.z * q;
    out.rgba[0] = static_cast<s32>(corner.col.x);
    out.rgba[1] = static_cast<s32>(corner.col.y);
    out.rgba[2] = static_cast<s32>(corner.col.z);
    out.rgba[3] = static_cast<s32>(corner.col.w);
    return out;
}

Corner seed(const vu::FrameConstants& frame, const TestVertex& v)
{
    const Vec4 clip = transform({ v.pos.x, v.pos.y, v.pos.z, 1.0f }, frame.view_projection);
    return { clip,
             { static_cast<f32>(v.color.r), static_cast<f32>(v.color.g), static_cast<f32>(v.color.b),
               static_cast<f32>(v.color.a) },
             { v.s, v.t, 1.0f, 0.0f } };
}

// The fan the clipper sends for a triangle: near plane, +X, -X, +Y, -Y, then from corner 0.
u32 reference_fan(const vu::FrameConstants& frame, const TestVertex* triangle, GsVertex* out)
{
    Corner a[16];
    Corner b[16];
    a[0] = seed(frame, triangle[0]);
    a[1] = seed(frame, triangle[1]);
    a[2] = seed(frame, triangle[2]);

    u32 count = 3;
    count = clip_pass(frame, a, count, b, Axis::Z, 1.0f);
    count = count != 0 ? clip_pass(frame, b, count, a, Axis::X, 1.0f) : 0;
    count = count != 0 ? clip_pass(frame, a, count, b, Axis::X, -1.0f) : 0;
    count = count != 0 ? clip_pass(frame, b, count, a, Axis::Y, 1.0f) : 0;
    count = count != 0 ? clip_pass(frame, a, count, b, Axis::Y, -1.0f) : 0;

    u32 vertices = 0;
    for (u32 i = 1; i + 1 < count; ++i)
    {
        out[vertices++] = project(frame, b[0]);
        out[vertices++] = project(frame, b[i]);
        out[vertices++] = project(frame, b[i + 1]);
    }
    return vertices;
}

// Window A's vertices as the program left them; its tag's NLOOP is how many.
u32 read_window(u32 window, GsVertex* out, u32 capacity)
{
    const u32 count = vu1_word(window, 0) & 0x7FFFu;
    for (u32 i = 0; i < count && i < capacity; ++i)
    {
        const u32 q = window + 1 + i * 3;
        GsVertex& v = out[i];
        for (u32 lane = 0; lane < 3; ++lane)
        {
            v.stq[lane] = vu1_float(q, lane);
            v.xyz[lane] = vu1_int(q + 2, lane);
        }
        for (u32 lane = 0; lane < 4; ++lane)
        {
            v.rgba[lane] = vu1_int(q + 1, lane);
        }
        v.adc = (vu1_word(q + 2, 3) & 0x8000u) != 0;
    }
    return count;
}

// XYZ within half a pixel (12.4: 8 units) and depth within 16, ST within 0.1%, colour within 1.
void check_vertex(test::Context& ember_ctx, const GsVertex& got, const GsVertex& want)
{
    EMBER_CHECK_NEAR(static_cast<f32>(got.xyz[0]), static_cast<f32>(want.xyz[0]), 8.0f);
    EMBER_CHECK_NEAR(static_cast<f32>(got.xyz[1]), static_cast<f32>(want.xyz[1]), 8.0f);
    EMBER_CHECK_NEAR(static_cast<f32>(got.xyz[2]), static_cast<f32>(want.xyz[2]), 16.0f);
    for (u32 i = 0; i < 3; ++i)
    {
        const f32 scale = want.stq[i] < 0.0f ? -want.stq[i] : want.stq[i];
        EMBER_CHECK_NEAR(got.stq[i], want.stq[i], 1e-3f * (scale > 1.0f ? scale : 1.0f));
    }
    for (u32 i = 0; i < 4; ++i)
    {
        EMBER_CHECK_NEAR(static_cast<f32>(got.rgba[i]), static_cast<f32>(want.rgba[i]), 1.0f);
    }
}

// Runs StaticLit on one triangle and compares window A with the reference fan, every corner
// inside the band (ADC clear).
void check_static_triangle(test::Context& ember_ctx, const TestVertex* triangle, u32 expected_vertices)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    vu::StaticLitDraw draw;
    unlit_header(rig, draw);
    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::StaticLit);
    draw_static(list, entry, draw, triangle, 3);
    rig.send();

    GsVertex want[24];
    const u32 wanted = reference_fan(rig.frame, triangle, want);
    EMBER_CHECK_EQ(wanted, expected_vertices); // the reference agrees with the geometry's intent

    GsVertex got[24];
    const u32 count = read_window(vu::kWindowsAddress, got, 24);
    EMBER_REQUIRE(count == wanted);
    for (u32 i = 0; i < count; ++i)
    {
        check_vertex(ember_ctx, got[i], want[i]);
        EMBER_CHECK(!got[i].adc);
    }

    // The window state moved to window B, its step reversed.
    EMBER_CHECK_EQ(vu1_int16(7, 0), static_cast<s32>(vu::kWindowsAddress + vu::kWindowQwords));
    EMBER_CHECK_EQ(vu1_int16(7, 1), -static_cast<s32>(vu::kWindowQwords));
}

// ---- Displace's input and the EE reference -----------------------------------------------------

static test_fixtures::TestDisplacement s_displacement;

f32 half_height(f32 /*u*/, f32 /*v*/)
{
    return 0.5f;
}

f32 ramp_height(f32 u, f32 /*v*/)
{
    return u;
}

// A surface facing the camera (+z), half extent 1, at `centre`.
renderer::DisplacedSurfaceDesc facing_camera(const Vec3& centre)
{
    const renderer::TangentFrame frame = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
    return { &s_displacement.image, frame, centre, 1.0f };
}

// A head lit to exactly 1.0 (ground 1, nothing else) with a material scale that makes the white
// point white (255, alpha 128: Color::opaque's), one opaque untextured pass with the PRIM `send`
// takes.
void displace_head(const Rig& rig, vu::DisplaceHead& head, const renderer::DisplacedShape& shape, vu::PatchSend send,
                   u32 px, u32 py)
{
    renderer::ModelLights lights;
    lights.up = { 0.0f, 1.0f, 0.0f };
    lights.ground = { 1.0f, 1.0f, 1.0f };
    vu::set_static_lit_draw(head.draw, rig.frame.view_projection, lights, { 255.0f, 255.0f, 255.0f, 128.0f });

    vu::StaticLitPassRegisters pass;
    pass.alpha = vu::static_lit_alpha(renderer::PassBlend::Opaque, 128);
    pass.test = gs::test({ .depth = gs::ZTest::GEqual });
    pass.zbuf = rig.device.depth_register(true);
    pass.prim = vu::displace_prim(false, renderer::PassBlend::Opaque, send, false);
    vu::set_static_lit_pass(head.draw, 0, pass);

    vu::set_displace_shape(head.shape, shape);
    vu::set_displace_patch(head.patch, shape, px, py, send == vu::PatchSend::Triangles);
}

// The patch behind its head: the head unpacked at TOPS, the points REF'd as the backend sends them.
void draw_patch(dma::DisplayList& list, u32 entry, const vu::DisplaceHead& head, const renderer::DisplacedShape& shape,
                u32 px, u32 py)
{
    const std::span<Qword> out =
        list.unpack(vif::UnpackFormat::V4_32, vu::kDisplaceHeadQwords, 0, vif::kNop, vif::UnpackAddress::AddTops);
    std::memcpy(static_cast<void*>(out.data()), &head, sizeof(head));

    const u32 quads = shape.quads;
    const u32 stride = renderer::displacement_patch_stride(quads);
    const std::span<const renderer::DisplacementPoint> points =
        s_displacement.image.levels[renderer::displacement_level(quads)];
    sys::write_back(points);
    list.ref(points.data() + (py * renderer::kDisplacementPatches + px) * stride, stride / 2, vif::kNop,
             vif::unpack(vif::UnpackFormat::V4_16, renderer::displacement_patch_points(quads), vu::kDisplaceHeadQwords,
                         vif::UnpackAddress::AddTops));
    list.mscal(entry);
}

// The patch's point at (i, j) of it (0 to quads), as the reference has it, white.
TestVertex patch_point(const renderer::DisplacedShape& shape, u32 px, u32 py, u32 i, u32 j)
{
    const renderer::DisplacedVertex v =
        renderer::displace_point(shape, s_displacement.image, px * shape.quads + i, py * shape.quads + j);
    return { v.position, v.st.x, v.st.y };
}

// ---- VRAM probes -------------------------------------------------------------------------------

struct Capture
{
    mem::UniquePtr<u8[]> rgb;
    u32 width = 0;

    bool read(gs::Device& device)
    {
        width = device.width();
        const usize bytes = static_cast<usize>(device.width()) * device.height() * 3;
        rgb = mem::make_unique<u8[]>(mem::Tag::Tests, bytes);
        return device.capture(gs::Target::Draw, { rgb.get(), bytes });
    }

    bool is(u32 x, u32 y, u8 r, u8 g, u8 b) const
    {
        const u8* const p = rgb.get() + (static_cast<usize>(y) * width + x) * 3;
        const auto near = [](u8 got, u8 want)
        {
            return (got > want ? got - want : want - got) <= 2;
        };
        return near(p[0], r) && near(p[1], g) && near(p[2], b);
    }
};

} // namespace

// ------------------------------------------------------------------------------------------------
// StaticLit

EMBER_TEST(VuStaticLit, TriangleInsideIsProjected)
{
    const TestVertex triangle[3] = { { { -1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, Color::opaque(255, 0, 0) },
                                     { { 1.0f, -1.0f, -4.0f }, 1.0f, 0.0f, Color::opaque(0, 255, 0) },
                                     { { 0.0f, 1.0f, -4.0f }, 0.5f, 1.0f, Color::opaque(0, 0, 255) } };
    check_static_triangle(ember_ctx, triangle, 3);
}

EMBER_TEST(VuStaticLit, TriangleAcrossTheNearPlaneIsClipped)
{
    // The third corner is behind the eye: the near plane cuts two edges, leaving a quad.
    const TestVertex triangle[3] = { { { -1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, Color::opaque(255, 0, 0) },
                                     { { 1.0f, -1.0f, -4.0f }, 1.0f, 0.0f, Color::opaque(0, 255, 0) },
                                     { { 0.0f, 1.0f, 2.0f }, 0.5f, 1.0f, Color::opaque(0, 0, 255) } };
    check_static_triangle(ember_ctx, triangle, 6);
}

EMBER_TEST(VuStaticLit, TriangleAcrossTheGuardBandIsClipped)
{
    // The third corner is far right, past the guard band: +X cuts two edges, leaving a quad.
    const TestVertex triangle[3] = { { { -1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, Color::opaque(255, 0, 0) },
                                     { { 1.0f, -1.0f, -4.0f }, 1.0f, 0.0f, Color::opaque(0, 255, 0) },
                                     { { 40.0f, 8.0f, -4.0f }, 0.5f, 1.0f, Color::opaque(0, 0, 255) } };
    check_static_triangle(ember_ctx, triangle, 6);
}

EMBER_TEST(VuStaticLit, TriangleBehindTheEyeSendsNothing)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    const TestVertex triangle[3] = { { { -1.0f, -1.0f, 4.0f } }, { { 1.0f, -1.0f, 4.0f } }, { { 0.0f, 1.0f, 4.0f } } };

    vu::StaticLitDraw draw;
    unlit_header(rig, draw);
    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::StaticLit);
    draw_static(list, entry, draw, triangle, 3);
    rig.send();

    // Window A was opened (its tag written, NLOOP 0) and never kicked: the state still names it.
    EMBER_CHECK_EQ(vu1_word(vu::kWindowsAddress, 0) & 0xFFFFu, 0u);
    EMBER_CHECK_EQ(vu1_int16(7, 0), static_cast<s32>(vu::kWindowsAddress));
}

EMBER_TEST(VuStaticLit, ClippedTriangleDrawsInsideItsEdges)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    // The guard band triangle, red: from (264, 280) and (376, 280) on the buffer to far off its
    // top right, so at x = 600 it spans about y 206 to 228.
    const Color red = Color::opaque(255, 0, 0);
    const TestVertex triangle[3] = { { { -1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, red },
                                     { { 1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, red },
                                     { { 40.0f, 8.0f, -4.0f }, 0.0f, 0.0f, red } };

    vu::StaticLitDraw draw;
    unlit_header(rig, draw);
    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::StaticLit);
    draw_static(list, entry, draw, triangle, 3);
    rig.send();

    Capture capture;
    EMBER_REQUIRE(capture.read(rig.device));
    EMBER_CHECK(capture.is(600, 217, 255, 0, 0));
    EMBER_CHECK(capture.is(320, 278, 255, 0, 0));
    EMBER_CHECK(capture.is(600, 250, 0, 0, 0));
    EMBER_CHECK(capture.is(100, 100, 0, 0, 0));
    EMBER_CHECK(capture.is(320, 300, 0, 0, 0));
}

EMBER_TEST(VuStaticLit, VerticesAreLitAsTheReference)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    // Every term at once: the hemisphere, a directional light from the upper left and two point
    // lights, over three normals and colours; the material a warm grey.
    renderer::Lights lights;
    lights.sky = { 0.5f, 0.6f, 0.7f };
    lights.ground = { 0.2f, 0.1f, 0.05f };
    lights.direction = normalize(Vec3{ 1.0f, -1.0f, -1.0f });
    lights.directional = { 0.6f, 0.5f, 0.4f };
    lights.points.push_back({ { -1.0f, 1.0f, -3.0f }, 4.0f, { 0.8f, 0.2f, 0.1f } });
    lights.points.push_back({ { 1.5f, -0.5f, -2.5f }, 3.0f, { 0.1f, 0.3f, 0.9f } });
    const Color material = Color::opaque(240, 220, 200);
    const renderer::ModelLights model = renderer::to_model_space(lights, Mat4::identity());

    const TestVertex triangle[3] = {
        { { -1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, Color::opaque(255, 255, 255), normalize(Vec3{ -0.3f, 0.2f, 1.0f }) },
        { { 1.0f, -1.0f, -4.0f }, 1.0f, 0.0f, Color::opaque(200, 255, 150), normalize(Vec3{ 0.5f, -0.4f, 0.8f }) },
        { { 0.0f, 1.0f, -4.0f }, 0.5f, 1.0f, Color::opaque(255, 128, 255), Vec3{ 0.0f, 1.0f, 0.0f } },
    };

    vu::StaticLitDraw draw;
    vu::set_static_lit_draw(draw, rig.frame.view_projection, model, renderer::material_scale(material));
    vu::StaticLitPassRegisters pass;
    pass.test = gs::test({ .depth = gs::ZTest::GEqual });
    pass.zbuf = rig.device.depth_register(true);
    pass.prim = vu::static_lit_prim(false, renderer::PassBlend::Opaque);
    vu::set_static_lit_pass(draw, 0, pass);

    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::StaticLit);
    draw_static(list, entry, draw, triangle, 3);
    rig.send();

    GsVertex got[3];
    EMBER_REQUIRE(read_window(vu::kWindowsAddress, got, 3) == 3);
    for (u32 i = 0; i < 3; ++i)
    {
        const renderer::GsColor want = renderer::shade(
            renderer::light_vertex(model, triangle[i].pos, triangle[i].normal), triangle[i].color, material);
        EMBER_CHECK_NEAR(static_cast<f32>(got[i].rgba[0]), static_cast<f32>(want.r), 1.0f);
        EMBER_CHECK_NEAR(static_cast<f32>(got[i].rgba[1]), static_cast<f32>(want.g), 1.0f);
        EMBER_CHECK_NEAR(static_cast<f32>(got[i].rgba[2]), static_cast<f32>(want.b), 1.0f);
        EMBER_CHECK_NEAR(static_cast<f32>(got[i].rgba[3]), static_cast<f32>(want.a), 1.0f);
    }
}

EMBER_TEST(VuStaticLit, EachPassKicksTheWindowAgain)
{
    // One triangle, then the same with one and two Add passes (FIX 1.0, depth equal): each pass
    // adds the colour again where the first drew.
    const Color colour = Color::opaque(60, 30, 10);
    const TestVertex triangle[3] = { { { -1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, colour },
                                     { { 1.0f, -1.0f, -4.0f }, 0.0f, 0.0f, colour },
                                     { { 0.0f, 1.0f, -4.0f }, 0.0f, 0.0f, colour } };

    for (u32 extra = 0; extra < 3; ++extra)
    {
        Rig rig;
        EMBER_REQUIRE(rig.ok);
        vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

        vu::StaticLitDraw draw;
        unlit_header(rig, draw, extra);
        dma::DisplayList& list = rig.begin();
        const u32 entry = rig.programs.bind(list, vu::Program::StaticLit);
        draw_static(list, entry, draw, triangle, 3);
        rig.send();

        Capture capture;
        EMBER_REQUIRE(capture.read(rig.device));
        const u32 times = extra + 1;
        EMBER_CHECK(capture.is(320, 260, static_cast<u8>(60 * times), static_cast<u8>(30 * times),
                               static_cast<u8>(10 * times)));
        EMBER_CHECK(capture.is(100, 100, 0, 0, 0));
    }
}

// ------------------------------------------------------------------------------------------------
// Displace

EMBER_TEST(VuDisplace, StripPatchIsProjected)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    // A level 1 patch: one row of one quad, sent as one strip of four vertices.
    s_displacement.build(half_height, 0.0f, 0.0f, 1.0f);
    const renderer::DisplacedShape shape = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, -4.0f }), 0.4f, 1);
    vu::DisplaceHead head;
    displace_head(rig, head, shape, vu::PatchSend::Strips, 2, 5);

    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::Displace);
    draw_patch(list, entry, head, shape, 2, 5);
    rig.send();

    GsVertex got[8];
    EMBER_REQUIRE(read_window(vu::kWindowsAddress, got, 8) == 4);
    const u32 order[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } }; // (i, j): top, bottom, top, bottom
    for (u32 k = 0; k < 4; ++k)
    {
        check_vertex(ember_ctx, got[k],
                     project(rig.frame, seed(rig.frame, patch_point(shape, 2, 5, order[k][0], order[k][1]))));
        EMBER_CHECK_EQ(got[k].adc, k < 2);
    }
}

EMBER_TEST(VuDisplace, TrianglePatchSendsTheStripsTriangles)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    s_displacement.build(half_height, 0.0f, 0.0f, 1.0f);
    const renderer::DisplacedShape shape = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, -4.0f }), 0.4f, 1);
    vu::DisplaceHead head;
    displace_head(rig, head, shape, vu::PatchSend::Triangles, 6, 1);

    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::Displace);
    draw_patch(list, entry, head, shape, 6, 1);
    rig.send();

    // The strip's diagonal: (top 0, bottom 0, top 1), then (bottom 0, top 1, bottom 1).
    GsVertex got[8];
    EMBER_REQUIRE(read_window(vu::kWindowsAddress, got, 8) == 6);
    const u32 order[6][2] = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
    for (u32 k = 0; k < 6; ++k)
    {
        check_vertex(ember_ctx, got[k],
                     project(rig.frame, seed(rig.frame, patch_point(shape, 6, 1, order[k][0], order[k][1]))));
        EMBER_CHECK(!got[k].adc);
    }
}

EMBER_TEST(VuDisplace, FinestPatchFillsWindowsInTurn)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    // Level 8: eight strips of 18 vertices, two to a 50-vertex window, so four windows: A, B, A, B.
    s_displacement.build(ramp_height, 1.0f, 0.0f, 2.0f);
    const renderer::DisplacedShape shape = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, -5.0f }), 0.3f, 8);
    vu::DisplaceHead head;
    displace_head(rig, head, shape, vu::PatchSend::Strips, 4, 4);

    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::Displace);
    draw_patch(list, entry, head, shape, 4, 4);
    rig.send();

    // The window state is back at A; B holds the last two strips, rows 6-7 and 7-8.
    EMBER_CHECK_EQ(vu1_int16(7, 0), static_cast<s32>(vu::kWindowsAddress));
    GsVertex got[50];
    EMBER_REQUIRE(read_window(vu::kWindowsAddress + vu::kWindowQwords, got, 50) == 36);
    for (u32 strip = 0; strip < 2; ++strip)
    {
        for (u32 i = 0; i <= 8; ++i)
        {
            for (u32 bottom = 0; bottom < 2; ++bottom)
            {
                const GsVertex& v = got[strip * 18 + i * 2 + bottom];
                check_vertex(ember_ctx, v,
                             project(rig.frame, seed(rig.frame, patch_point(shape, 4, 4, i, 6 + strip + bottom))));
                EMBER_CHECK_EQ(v.adc, i == 0);
            }
        }
    }
}

EMBER_TEST(VuDisplace, PatchAcrossTheNearPlaneIsClipped)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);
    vu::set_view_projection(rig.frame, test_view_projection(), vu::viewport(rig.device));

    // Height u, moved out by 0.4 from z = -1.175: the patch from u = 0.375 to 0.5 runs from z =
    // -1.025 (inside) to -0.975 (nearer than the near plane, 1), so both its triangles are cut.
    s_displacement.build(ramp_height, 1.0f, 0.0f, 2.0f);
    const renderer::DisplacedShape shape = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, -1.175f }), 0.4f, 1);
    vu::DisplaceHead head;
    displace_head(rig, head, shape, vu::PatchSend::Triangles, 3, 3);

    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::Displace);
    draw_patch(list, entry, head, shape, 3, 3);
    rig.send();

    const TestVertex first[3] = { patch_point(shape, 3, 3, 0, 0), patch_point(shape, 3, 3, 0, 1),
                                  patch_point(shape, 3, 3, 1, 0) };
    const TestVertex second[3] = { patch_point(shape, 3, 3, 0, 1), patch_point(shape, 3, 3, 1, 0),
                                   patch_point(shape, 3, 3, 1, 1) };
    GsVertex want[48];
    u32 wanted = reference_fan(rig.frame, first, want);
    wanted += reference_fan(rig.frame, second, want + wanted);
    EMBER_CHECK(wanted > 6); // the near plane added corners

    GsVertex got[50];
    const u32 count = read_window(vu::kWindowsAddress, got, 50);
    EMBER_REQUIRE(count == wanted);
    for (u32 i = 0; i < count; ++i)
    {
        check_vertex(ember_ctx, got[i], want[i]);
        EMBER_CHECK(!got[i].adc);
    }
}

// ------------------------------------------------------------------------------------------------
// CanvasTriangles

EMBER_TEST(VuCanvasTriangles, BatchesFillBothHalvesWithoutAFlush)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);

    namespace canvas = vusl::CanvasTriangles;
    const gs::GifTag tag =
        gs::gif_tag_with_prim(3, true, gs::GifFlag::Packed, gs::gif_regs(gs::GifReg::Rgbaq, gs::GifReg::Xyz2),
                              gs::prim({ .type = gs::PrimType::Triangle }));

    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::CanvasTriangles);
    for (u32 batch = 0; batch < 2; ++batch)
    {
        const u32 qwords = vu::kCanvasHeadQwords + 3 * vu::kCanvasVertexQwords;
        const std::span<Qword> out =
            list.unpack(vif::UnpackFormat::V4_32, qwords, 0, vif::kNop, vif::UnpackAddress::AddTops);
        std::memset(out.data(), 0, out.size_bytes());
        out[0].sw[3] = 3;
        out[1].dw[0] = tag.lo;
        out[1].dw[1] = tag.hi;
        for (u32 i = 0; i < 3; ++i)
        {
            // Batch b, vertex i: colour (10b + i, 20, 30, 128) at (100 + 10i, 50 + 100b).
            const f32 vertex[8] = {
                static_cast<f32>(10 * batch + i),   20.0f, 30.0f, 128.0f, static_cast<f32>(100 + 10 * i),
                static_cast<f32>(50 + 100 * batch), 0.0f,  0.0f
            };
            std::memcpy(&out[vu::kCanvasHeadQwords + i * vu::kCanvasVertexQwords], vertex, sizeof(vertex));
        }
        list.mscal(entry);
    }
    rig.send();

    // Batch 0 in the half at BASE, batch 1 in the one at BASE + OFFSET, each with its packet after it.
    for (u32 batch = 0; batch < 2; ++batch)
    {
        const u32 half = vu::kInputBase + batch * vu::kInputHalfQwords;
        EMBER_CHECK_EQ(vu1_word(half, 3) & 0xFFFFu, 3u);

        const u32 packet = half + static_cast<u32>(canvas::BatchPacket(3));
        EMBER_CHECK_EQ(vu1_word(packet, 0), static_cast<u32>(tag.lo));
        for (u32 i = 0; i < 3; ++i)
        {
            const u32 q = packet + 1 + i * 2;
            EMBER_CHECK_EQ(vu1_int(q, 0), static_cast<s32>(10 * batch + i));
            EMBER_CHECK_EQ(vu1_int(q, 3), 128);
            EMBER_CHECK_EQ(vu1_int(q + 1, 0), static_cast<s32>((rig.device.origin_x() + 100 + 10 * i) * 16));
            EMBER_CHECK_EQ(vu1_int(q + 1, 1), static_cast<s32>((rig.device.origin_y() + 50 + 100 * batch) * 16));
        }
    }

    // The frame constants were not touched.
    EMBER_CHECK_EQ(vu1_int16(7, 0), static_cast<s32>(vu::kWindowsAddress));
}

// ------------------------------------------------------------------------------------------------
// Passthrough

EMBER_TEST(VuPassthrough, PacketReachesTheGs)
{
    Rig rig;
    EMBER_REQUIRE(rig.ok);

    // An A+D packet: a green SPRITE from (100, 100) to (200, 150) on the buffer.
    const u32 x = rig.device.origin_x();
    const u32 y = rig.device.origin_y();
    const u64 values[4] = { gs::prim({ .type = gs::PrimType::Sprite }), gs::rgbaq(0, 255, 0, 128),
                            gs::xyz(gs::to_fixed_12_4(x + 100), gs::to_fixed_12_4(y + 100), 0),
                            gs::xyz(gs::to_fixed_12_4(x + 200), gs::to_fixed_12_4(y + 150), 0) };
    const gs::Reg regs[4] = { gs::Reg::Prim, gs::Reg::Rgbaq, gs::Reg::Xyz2, gs::Reg::Xyz2 };

    dma::DisplayList& list = rig.begin();
    const u32 entry = rig.programs.bind(list, vu::Program::Passthrough);
    const std::span<Qword> packet = list.unpack(vif::UnpackFormat::V4_32, 5, 0, vif::kNop, vif::UnpackAddress::AddTops);
    const gs::GifTag tag = gs::ad_tag(4, true);
    packet[0].dw[0] = tag.lo;
    packet[0].dw[1] = tag.hi;
    for (u32 i = 0; i < 4; ++i)
    {
        packet[1 + i].dw[0] = values[i];
        packet[1 + i].dw[1] = static_cast<u64>(regs[i]);
    }
    list.mscal(entry);
    rig.send();

    Capture capture;
    EMBER_REQUIRE(capture.read(rig.device));
    EMBER_CHECK(capture.is(150, 125, 0, 255, 0));
    EMBER_CHECK(capture.is(100, 100, 0, 255, 0));
    EMBER_CHECK(capture.is(99, 125, 0, 0, 0));
    EMBER_CHECK(capture.is(150, 150, 0, 0, 0)); // a sprite draws up to, not including, its far corner
}

#endif // EMBER_PLATFORM_PS2
