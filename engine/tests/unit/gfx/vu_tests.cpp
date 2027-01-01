// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vu_tests.cpp
// Brief: vu::ProgramManager and the VU1 frame constants (engine/ps2/gfx/vu/) on both platforms,
//        with fake programs and a memcpy for the scratchpad drain: what a bind uploads and where
//        (resident programs once, the clipper with its first caller, the swap region's bumps and
//        evictions, invalidate), the REF + MPG pieces it writes, init's fit checks, and the frame
//        constants' mapping and commands. The real programs run in vu_programs_tests.cpp (PS2).
// ================================================================================================

#include "ember/engine/ps2/gfx/dma/display_list.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/ps2/gfx/vu/frame_constants.hpp"
#include "ember/engine/ps2/gfx/vu/program_manager.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::gfx;

namespace
{

constexpr u32 kRingQwords = 1024;

alignas(64) static Qword s_scratchpad[1024];
alignas(64) static Qword s_ring[kRingQwords];

// Fake code: 16-byte aligned qwords no test reads, only REFs.
alignas(16) static Qword s_code[1024];

void memcpy_start(void* /*user*/, const Qword* half, u32 qwords, Qword* destination)
{
    std::memcpy(destination, half, static_cast<usize>(qwords) * 16);
}

void memcpy_wait(void* /*user*/) {}

void no_restart(void* /*user*/)
{
    EMBER_ASSERT_MSG(false, "the test ring is never full");
}

// A display list over the test ring, begun.
struct List
{
    dma::DisplayList list;
    dma::ChainRing ring{ { s_ring, kRingQwords } };

    List()
    {
        dma::DrainHook drain;
        drain.start = &memcpy_start;
        drain.wait = &memcpy_wait;
        dma::RestartHook restart;
        restart.restart = &no_restart;
        list.init({ s_scratchpad, 1024 }, drain, restart);
        list.begin(ring);
    }
};

// The chain's tags in order, up to its END: id, QWC, ADDR and the two VIFcodes; and the payload
// that follows a CNT.
struct Tag
{
    u32 id = 0;
    u32 qwords = 0;
    u32 address = 0;
    u32 vif0 = 0;
    u32 vif1 = 0;
    const Qword* payload = nullptr;
};

constexpr u32 kCnt = 1;
constexpr u32 kRef = 3;
constexpr u32 kEnd = 7;

u32 read_tags(const Qword* chain, Tag* out, u32 capacity)
{
    u32 count = 0;
    u32 at = 0;
    while (count < capacity)
    {
        const Qword& qword = chain[at];
        Tag& tag = out[count++];
        tag.id = static_cast<u32>(qword.dw[0] >> 28) & 7u;
        tag.qwords = static_cast<u32>(qword.dw[0]) & 0xFFFFu;
        tag.address = static_cast<u32>(qword.dw[0] >> 32) & 0x7FFFFFFFu;
        tag.vif0 = qword.sw[2];
        tag.vif1 = qword.sw[3];
        tag.payload = &chain[at + 1];

        if (tag.id == kEnd)
        {
            break;
        }
        at += tag.id == kCnt ? 1 + tag.qwords : 1;
    }
    return count;
}

// The uploads in a closed chain: each REF with MPG, as (address, instructions, code qword).
struct Upload
{
    u32 address = 0;
    u32 instructions = 0;
    u32 code_address = 0;
};

u32 read_uploads(const Qword* chain, Upload* out, u32 capacity)
{
    Tag tags[64];
    const u32 count = read_tags(chain, tags, 64);
    u32 uploads = 0;
    for (u32 i = 0; i < count && uploads < capacity; ++i)
    {
        if (tags[i].id != kRef)
        {
            continue;
        }
        const u32 num = (tags[i].vif1 >> 16) & 0xFFu;
        out[uploads++] = { tags[i].vif1 & 0xFFFFu, num == 0 ? 256u : num, tags[i].address };
    }
    return uploads;
}

// A table of the programs over s_code: `qwords` each, with the residencies given; Displace shares
// StaticLit's code and residency, so it fits wherever StaticLit does and changes no layout.
struct Table
{
    vu::ProgramCode programs[vu::kProgramCount];
    vu::ProgramCode clipper;
};

Table make_table(u32 passthrough_qwords, vu::Residency passthrough, u32 canvas_qwords, vu::Residency canvas,
                 u32 static_qwords, vu::Residency static_residency, u32 clipper_qwords)
{
    Table table;
    u32 at = 0;
    table.programs[0] = { "Passthrough", { s_code + at, passthrough_qwords }, passthrough, false };
    at += passthrough_qwords;
    table.programs[1] = { "CanvasTriangles", { s_code + at, canvas_qwords }, canvas, false };
    at += canvas_qwords;
    table.programs[2] = { "StaticLit", { s_code + at, static_qwords }, static_residency, true };
    table.programs[3] = { "Displace", { s_code + at, static_qwords }, static_residency, true };
    at += static_qwords;
    static_assert(vu::kProgramCount == 4, "a Program was added: give it its entry here");
    table.clipper = { "Clipper", { s_code + at, clipper_qwords }, vu::Residency::Resident, false };
    return table;
}

u32 code_address(const vu::ProgramCode& code, u32 qword = 0)
{
    return dma::dma_address(code.code.data() + qword);
}

} // namespace

// ------------------------------------------------------------------------------------------------
// ProgramManager

EMBER_TEST(VuPrograms, ResidentProgramsUploadOnceFromZero)
{
    const Table table =
        make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
    vu::ProgramManager manager;
    EMBER_REQUIRE(manager.init(table.programs, table.clipper, 1984));
    EMBER_CHECK_EQ(manager.resident_instructions(), 40u);
    EMBER_CHECK_EQ(manager.swap_instructions(), 1944u);

    List l;
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::Passthrough), 0u);
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::CanvasTriangles), 8u);
    const u32 used = l.list.ring_used_qwords();

    // Bound again: nothing written.
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::Passthrough), 0u);
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::CanvasTriangles), 8u);
    EMBER_CHECK_EQ(l.list.ring_used_qwords(), used);

    Upload uploads[8];
    EMBER_REQUIRE(read_uploads(l.list.close(), uploads, 8) == 2u);
    EMBER_CHECK_EQ(uploads[0].address, 0u);
    EMBER_CHECK_EQ(uploads[0].instructions, 8u);
    EMBER_CHECK_EQ(uploads[0].code_address, code_address(table.programs[0]));
    EMBER_CHECK_EQ(uploads[1].address, 8u);
    EMBER_CHECK_EQ(uploads[1].instructions, 32u);
    EMBER_CHECK_EQ(uploads[1].code_address, code_address(table.programs[1]));

    EMBER_CHECK_EQ(manager.stats().uploads, 2u);
    EMBER_CHECK_EQ(manager.stats().library_uploads, 0u);
    EMBER_CHECK_EQ(manager.stats().upload_qwords, 20u);
    EMBER_CHECK(!manager.clipper_loaded());
}

EMBER_TEST(VuPrograms, ClipperUploadsWithItsFirstCaller)
{
    const Table table =
        make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
    vu::ProgramManager manager;
    EMBER_REQUIRE(manager.init(table.programs, table.clipper, 1984));

    List l;
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::StaticLit), 40u); // the swap region's start
    EMBER_CHECK(manager.clipper_loaded());
    const u32 used = l.list.ring_used_qwords();
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::StaticLit), 40u);
    EMBER_CHECK_EQ(l.list.ring_used_qwords(), used);

    // The clipper first, at its fixed address, then the program.
    Upload uploads[8];
    EMBER_REQUIRE(read_uploads(l.list.close(), uploads, 8) == 2u);
    EMBER_CHECK_EQ(uploads[0].address, 1984u);
    EMBER_CHECK_EQ(uploads[0].instructions, 64u);
    EMBER_CHECK_EQ(uploads[0].code_address, code_address(table.clipper));
    EMBER_CHECK_EQ(uploads[1].address, 40u);
    EMBER_CHECK_EQ(uploads[1].instructions, 128u);

    EMBER_CHECK_EQ(manager.stats().uploads, 1u);
    EMBER_CHECK_EQ(manager.stats().library_uploads, 1u);
}

EMBER_TEST(VuPrograms, SwapRegionBumpsThenEvicts)
{
    // A swap region of 200 instructions: both swappables (80 each) fit side by side.
    {
        const Table table =
            make_table(4, vu::Residency::Resident, 40, vu::Residency::Swappable, 40, vu::Residency::Swappable, 16);
        vu::ProgramManager manager;
        EMBER_REQUIRE(manager.init(table.programs, table.clipper, 208));

        List l;
        EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::CanvasTriangles), 8u);
        EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::StaticLit), 88u);
        EMBER_CHECK(manager.loaded(vu::Program::CanvasTriangles) && manager.loaded(vu::Program::StaticLit));
        EMBER_CHECK_EQ(manager.stats().evictions, 0u);
        l.list.close();
    }

    // A swap region of 120: one at a time, each bind of the other evicting.
    const Table table =
        make_table(4, vu::Residency::Resident, 40, vu::Residency::Swappable, 40, vu::Residency::Swappable, 16);
    vu::ProgramManager manager;
    EMBER_REQUIRE(manager.init(table.programs, table.clipper, 128));

    List l;
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::Passthrough), 0u);
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::CanvasTriangles), 8u);
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::StaticLit), 8u);
    EMBER_CHECK(!manager.loaded(vu::Program::CanvasTriangles));
    EMBER_CHECK(manager.loaded(vu::Program::Passthrough)); // resident programs stay
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::CanvasTriangles), 8u);
    EMBER_CHECK(!manager.loaded(vu::Program::StaticLit));
    EMBER_CHECK_EQ(manager.stats().evictions, 2u);
    EMBER_CHECK(manager.clipper_loaded()); // never evicted

    // Passthrough, CanvasTriangles, the clipper, StaticLit, CanvasTriangles again.
    Upload uploads[8];
    EMBER_REQUIRE(read_uploads(l.list.close(), uploads, 8) == 5u);
    EMBER_CHECK_EQ(uploads[2].address, 128u);
    EMBER_CHECK_EQ(uploads[3].address, 8u);
    EMBER_CHECK_EQ(uploads[3].code_address, code_address(table.programs[2]));
    EMBER_CHECK_EQ(uploads[4].address, 8u);
    EMBER_CHECK_EQ(uploads[4].code_address, code_address(table.programs[1]));
}

EMBER_TEST(VuPrograms, InvalidateUploadsEverythingAgain)
{
    const Table table =
        make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
    vu::ProgramManager manager;
    EMBER_REQUIRE(manager.init(table.programs, table.clipper, 1984));

    List l;
    manager.bind(l.list, vu::Program::CanvasTriangles);
    manager.bind(l.list, vu::Program::StaticLit);
    manager.invalidate();
    EMBER_CHECK(!manager.loaded(vu::Program::CanvasTriangles) && !manager.clipper_loaded());

    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::StaticLit), 40u); // the swap region from its start
    EMBER_CHECK_EQ(manager.bind(l.list, vu::Program::CanvasTriangles), 8u);
    EMBER_CHECK_EQ(manager.stats().uploads, 4u);
    EMBER_CHECK_EQ(manager.stats().library_uploads, 2u);
    l.list.close();
}

EMBER_TEST(VuPrograms, LongProgramsUploadIn256InstructionPieces)
{
    // 200 qwords: 400 instructions, as 256 then 144.
    const Table table =
        make_table(200, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
    vu::ProgramManager manager;
    EMBER_REQUIRE(manager.init(table.programs, table.clipper, 1984));

    List l;
    manager.bind(l.list, vu::Program::Passthrough);

    Tag tags[8];
    const u32 count = read_tags(l.list.close(), tags, 8);
    EMBER_REQUIRE(count >= 2);
    EMBER_CHECK_EQ(tags[0].id, kRef);
    EMBER_CHECK_EQ(tags[0].qwords, 128u);
    EMBER_CHECK_EQ(tags[0].vif1, vif::mpg(256, 0));
    EMBER_CHECK_EQ(tags[0].address, code_address(table.programs[0]));
    EMBER_CHECK_EQ(tags[1].id, kRef);
    EMBER_CHECK_EQ(tags[1].qwords, 72u);
    EMBER_CHECK_EQ(tags[1].vif1, vif::mpg(144, 256));
    EMBER_CHECK_EQ(tags[1].address, code_address(table.programs[0], 128));
}

EMBER_TEST(VuPrograms, NamesProgramsAndAddresses)
{
    EMBER_CHECK(std::strcmp(vu::program_name(vu::Program::Passthrough), "Passthrough") == 0);
    EMBER_CHECK(std::strcmp(vu::program_name(vu::Program::CanvasTriangles), "CanvasTriangles") == 0);
    EMBER_CHECK(std::strcmp(vu::program_name(vu::Program::StaticLit), "StaticLit") == 0);

    const Table table =
        make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
    vu::ProgramManager manager;
    EMBER_REQUIRE(manager.init(table.programs, table.clipper, 1984));

    // Nothing is loaded yet.
    EMBER_CHECK(manager.program_name_for_address(0) == nullptr);

    List l;
    manager.bind(l.list, vu::Program::CanvasTriangles); // 8..39
    manager.bind(l.list, vu::Program::StaticLit);       // 40..167, and the clipper at 1984
    l.list.close();

    EMBER_CHECK(manager.program_name_for_address(0) == nullptr); // Passthrough is not loaded
    EMBER_CHECK(std::strcmp(manager.program_name_for_address(8), "CanvasTriangles") == 0);
    EMBER_CHECK(std::strcmp(manager.program_name_for_address(39), "CanvasTriangles") == 0);
    EMBER_CHECK(std::strcmp(manager.program_name_for_address(40), "StaticLit") == 0);
    EMBER_CHECK(manager.program_name_for_address(168) == nullptr);
    EMBER_CHECK(std::strcmp(manager.program_name_for_address(1984), "Clipper") == 0);
}

EMBER_TEST(VuPrograms, InitRejectsWhatDoesNotFit)
{
    // Resident 40 + the largest swappable 128 past a clipper at 160.
    {
        const Table table =
            make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
        vu::ProgramManager manager;
        EMBER_CHECK(!manager.init(table.programs, table.clipper, 160));
        EMBER_CHECK(!manager.initialized());
    }

    // The clipper past the end of micro memory.
    {
        const Table table =
            make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
        vu::ProgramManager manager;
        EMBER_CHECK(!manager.init(table.programs, table.clipper, 2000));
    }

    // Code that is not 16-byte aligned.
    {
        Table table =
            make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
        const u8* bytes = static_cast<const u8*>(static_cast<const void*>(s_code));
        table.programs[1].code = { static_cast<const Qword*>(static_cast<const void*>(bytes + 8)), 16 };
        vu::ProgramManager manager;
        EMBER_CHECK(!manager.init(table.programs, table.clipper, 1984));
    }

    // Exactly full: resident 40 + 128 + a clipper of 64 at 168 that ends one short of 2048 is
    // fine; at 1984 it ends exactly at 2048.
    {
        const Table table =
            make_table(4, vu::Residency::Resident, 16, vu::Residency::Resident, 64, vu::Residency::Swappable, 32);
        vu::ProgramManager manager;
        EMBER_CHECK(manager.init(table.programs, table.clipper, 168));
        vu::ProgramManager full;
        EMBER_CHECK(full.init(table.programs, table.clipper, 1984));
    }
}

// ------------------------------------------------------------------------------------------------
// Frame constants

EMBER_TEST(VuFrameConstants, InitSetsTheWindowsTagsAndClipper)
{
    vu::FrameConstants frame;
    vu::init_frame_constants(frame);

    EMBER_CHECK_EQ(frame.window, static_cast<s32>(vu::kWindowsAddress));
    EMBER_CHECK_EQ(frame.window_step, static_cast<s32>(vu::kWindowQwords));
    EMBER_CHECK_EQ(frame.clip_scale[0], vu::kGuardBandScale);
    EMBER_CHECK_EQ(frame.clip_scale[2], 1.0f);
    EMBER_CHECK_EQ(frame.clip_distance, vu::kClipDistanceScale);
    EMBER_CHECK_EQ(frame.clip_shrink, 1.0f - vu::kClipShrink);

    // The null tag: NLOOP 0, EOP 1.
    EMBER_CHECK_EQ(frame.null_tag.dw[0] & 0xFFFFu, 0x8000u);

    // StaticLit's window tag: NLOOP 0, EOP 0, no PRE (each pass's block sets PRIM), PACKED ST,
    // RGBAQ, XYZ2.
    const gs::GifTag expected =
        gs::gif_tag(0, false, gs::GifFlag::Packed, gs::gif_regs(gs::GifReg::St, gs::GifReg::Rgbaq, gs::GifReg::Xyz2));
    EMBER_CHECK_EQ(frame.window_tag.dw[0], expected.lo);
    EMBER_CHECK_EQ(frame.window_tag.dw[1], expected.hi);
    EMBER_CHECK_EQ((frame.window_tag.dw[0] >> 46) & 1u, 0u); // PRE
}

EMBER_TEST(VuFrameConstants, ViewProjectionMapsClipSpaceToTheWindow)
{
    vu::FrameConstants frame;
    vu::init_frame_constants(frame);

    vu::Viewport viewport;
    viewport.center_x = 2048.0f;
    viewport.center_y = 2048.0f;
    viewport.width = 640.0f;
    viewport.height = 448.0f;
    viewport.depth_max = 65535.0f;
    vu::set_view_projection(frame, Mat4::identity(), viewport);

    // What a program does: clip = v * view_projection; window = gs_offset + clip / w * gs_scale.
    const auto project = [&frame](f32 x, f32 y, f32 z, f32 out[3])
    {
        const Mat4& m = frame.view_projection;
        const f32 cx = x * m.rows[0].x + y * m.rows[1].x + z * m.rows[2].x + m.rows[3].x;
        const f32 cy = x * m.rows[0].y + y * m.rows[1].y + z * m.rows[2].y + m.rows[3].y;
        const f32 cz = x * m.rows[0].z + y * m.rows[1].z + z * m.rows[2].z + m.rows[3].z;
        const f32 cw = x * m.rows[0].w + y * m.rows[1].w + z * m.rows[2].w + m.rows[3].w;
        out[0] = frame.gs_offset[0] + cx / cw * frame.gs_scale[0];
        out[1] = frame.gs_offset[1] + cy / cw * frame.gs_scale[1];
        out[2] = (frame.gs_offset[2] + cz / cw * frame.gs_scale[2]) * 16.0f; // ftoi4
    };

    // NDC (1, 1) is the bottom-right corner: half the buffer from the centre; z +1 is the near
    // plane, the largest depth, and -1 the far one, 0.
    f32 corner[3];
    project(1.0f, 1.0f, 1.0f, corner);
    EMBER_CHECK_NEAR(corner[0], 2048.0f + 320.0f, 0.01f);
    EMBER_CHECK_NEAR(corner[1], 2048.0f + 224.0f, 0.01f);
    EMBER_CHECK_NEAR(corner[2], 65535.0f, 0.01f);

    f32 far_corner[3];
    project(-1.0f, -1.0f, -1.0f, far_corner);
    EMBER_CHECK_NEAR(far_corner[0], 2048.0f - 320.0f, 0.01f);
    EMBER_CHECK_NEAR(far_corner[1], 2048.0f - 224.0f, 0.01f);
    EMBER_CHECK_NEAR(far_corner[2], 0.0f, 0.01f);

    // The judged clip space: the screen's edge at 320 / 2048 of w, inside the 0.8 guard band.
    EMBER_CHECK_NEAR(frame.view_projection.rows[0].x, 320.0f / 2048.0f, 1e-6f);
    EMBER_CHECK_NEAR(frame.view_projection.rows[1].y, 224.0f / 2048.0f, 1e-6f);
    EMBER_CHECK(frame.view_projection.rows[0].x * vu::kGuardBandScale < 1.0f);
}

EMBER_TEST(VuFrameConstants, HdScreensFitTheWindow)
{
    // 720p's 1280x720 buffer and 1080i's 1920x512 fields (D-72): the screen's edge at half the
    // buffer from the centre, and the guard band the clipper judges (the screen scaled by
    // kGuardBandScale) still inside the 4096-pixel window, whose 12.4 registers hold it.
    const f32 sizes[][2] = { { 1280.0f, 720.0f }, { 1920.0f, 512.0f } };
    for (const auto& size : sizes)
    {
        vu::FrameConstants frame;
        vu::init_frame_constants(frame);
        vu::Viewport viewport;
        viewport.width = size[0];
        viewport.height = size[1];
        vu::set_view_projection(frame, Mat4::identity(), viewport);

        const f32 edge_x = frame.gs_offset[0] + frame.view_projection.rows[0].x * frame.gs_scale[0];
        const f32 edge_y = frame.gs_offset[1] + frame.view_projection.rows[1].y * frame.gs_scale[1];
        EMBER_CHECK_NEAR(edge_x, 2048.0f + size[0] * 0.5f, 0.01f);
        EMBER_CHECK_NEAR(edge_y, 2048.0f + size[1] * 0.5f, 0.01f);

        const f32 band_x = frame.view_projection.rows[0].x * vu::kGuardBandScale;
        EMBER_CHECK(band_x < 1.0f);
        EMBER_CHECK(2048.0f + band_x * 2048.0f < 4096.0f);
    }
}

EMBER_TEST(VuFrameConstants, WritesFlushBaseOffsetAndTheBlock)
{
    vu::FrameConstants frame;
    vu::init_frame_constants(frame);
    vu::set_canvas_mapping(frame, { 1.0f, 0.5f }, { 1728.0f, 1936.0f });

    List l;
    vu::write_frame_constants(l.list, frame);
    vu::write_view_projection(l.list, frame);

    Tag tags[16];
    const u32 count = read_tags(l.list.close(), tags, 16);
    EMBER_REQUIRE(count >= 5);

    // FLUSHE, then BASE and OFFSET for the double buffer, then the whole block at 0.
    EMBER_CHECK_EQ(tags[0].id, kCnt);
    EMBER_CHECK_EQ(tags[0].qwords, 0u);
    EMBER_CHECK_EQ(tags[0].vif0, vif::kFlushE);
    EMBER_CHECK_EQ(tags[1].vif0, vif::base(40));
    EMBER_CHECK_EQ(tags[1].vif1, vif::offset(306));
    EMBER_CHECK_EQ(tags[2].qwords, vu::kFrameQwords);
    EMBER_CHECK_EQ(tags[2].vif1, vif::unpack(vif::UnpackFormat::V4_32, vu::kFrameQwords, 0));
    EMBER_CHECK(std::memcmp(tags[2].payload, &frame, sizeof(frame)) == 0);

    // Mid-frame: FLUSHE, then the view-projection and the GS mapping only, before the window state.
    EMBER_CHECK_EQ(tags[3].vif0, vif::kFlushE);
    EMBER_CHECK_EQ(tags[4].qwords, 7u);
    EMBER_CHECK_EQ(tags[4].vif1, vif::unpack(vif::UnpackFormat::V4_32, 7, 0));
    EMBER_CHECK(std::memcmp(tags[4].payload, &frame, 7 * 16) == 0);
}
