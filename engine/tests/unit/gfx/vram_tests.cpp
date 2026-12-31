// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vram_tests.cpp
// Brief: GS memory on both platforms: texture footprints (gs/texture_layout.hpp), the block
//        allocator, the use plan's next uses, and the texture cache's commits, binds, evictions,
//        repacks and overflows, with the uploads it writes into a display list drained by memcpy.
//        The cache on the console's own scratchpad and VRAM is renderer_texture_tests.cpp's.
// ================================================================================================

#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/ps2/gfx/dma/display_list.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/ps2/gfx/gs/texture_layout.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/ps2/gfx/vram/allocator.hpp"
#include "ember/engine/ps2/gfx/vram/texture_cache.hpp"
#include "ember/engine/ps2/gfx/vram/use_plan.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::gfx;

namespace
{

// ---- A display list over a test ring, drained by memcpy ----------------------------------------

constexpr u32 kRingQwords = 2048;

alignas(64) static Qword s_scratchpad[1024];
alignas(64) static Qword s_ring[kRingQwords];

// Pixels nothing reads (only REF'd): one more than an IMAGE tag's largest chunk, and some.
alignas(16) static Qword s_pixels[gs::kMaxGifLoops + 100];

void memcpy_start(void* /*user*/, const Qword* half, u32 qwords, Qword* destination)
{
    std::memcpy(destination, half, static_cast<usize>(qwords) * 16);
}

void memcpy_wait(void* /*user*/) {}

void no_restart(void* /*user*/)
{
    EMBER_ASSERT_MSG(false, "the test ring is never full");
}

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

// How many FLUSHAs a closed chain carries: one before each burst of uploads.
u32 count_flushes(const Qword* chain)
{
    Tag tags[64];
    const u32 count = read_tags(chain, tags, 64);
    u32 flushes = 0;
    for (u32 i = 0; i < count; ++i)
    {
        flushes += tags[i].vif0 == vif::kFlushA ? 1 : 0;
    }
    return flushes;
}

// How many REF uploads a closed chain carries.
u32 count_refs(const Qword* chain)
{
    Tag tags[64];
    const u32 count = read_tags(chain, tags, 64);
    u32 refs = 0;
    for (u32 i = 0; i < count; ++i)
    {
        refs += tags[i].id == kRef ? 1 : 0;
    }
    return refs;
}

// A fake texture of `footprint` blocks: its pixels are a few qwords of s_pixels.
vram::TextureImage fake_image(u32 footprint)
{
    vram::TextureImage image;
    image.pixels = { s_pixels, 4 };
    image.psm = gs::Psm::Ct32;
    image.width = 8;
    image.height = 8;
    image.buffer_width = 1;
    image.footprint = footprint;
    return image;
}

// A cache of `count` textures of 16 blocks over an arena of `arena` blocks.
struct Cache
{
    vram::TextureCache cache;

    Cache(u32 count, u32 arena)
    {
        const bool ok = cache.init(8, 64, mem::Tag::Tests);
        EMBER_ASSERT(ok);
        cache.reset(0, arena);
        for (u32 i = 0; i < count; ++i)
        {
            cache.add(i, fake_image(16));
        }
    }

    ~Cache() { cache.shutdown(); }
};

} // namespace

// ------------------------------------------------------------------------------------------------
// Footprints

EMBER_TEST(Vram, FootprintsFromTheFarCorner)
{
    // 512 x 512 PSMT8: 4 x 8 pages of 128 x 64.
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::T8, 512, 512), 32u * gs::kBlocksPerPage);
    // 256 x 256 PSMCT32: 4 x 8 pages of 64 x 32, every byte.
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::Ct32, 256, 256) * 256, 256u * 256u * 4u);
    // 64 x 64 PSMCT32: two pages.
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::Ct32, 64, 64), 64u);
    // 32 x 32 PSMCT32: blocks 0-15 of a page (4 x 4 of 8 x 8).
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::Ct32, 32, 32), 16u);
    // 16 x 8 PSMCT32: blocks 0 and 1.
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::Ct32, 16, 8), 2u);
    // 128 x 16 PSMT8: a row of 8 blocks whose far one is block 21, not 8 blocks of bytes.
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::T8, 128, 16), 22u);

    // 64 x 64 PSMCT16: one page; 16 x 8: one block; 128 x 128 PSMT4: one page; 64 x 16: blocks 0-2
    // (PSMT4's 32 x 16 blocks are numbered 0, 2 across).
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::Ct16, 64, 64), 32u);
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::Ct16, 16, 8), 1u);
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::T4, 128, 128), 32u);
    EMBER_CHECK_EQ(gs::texture_footprint_blocks(gs::Psm::T4, 64, 16), 3u);

    EMBER_CHECK_EQ(gs::texture_buffer_width(gs::Psm::T8, 128), 2u);
    EMBER_CHECK_EQ(gs::texture_buffer_width(gs::Psm::T8, 64), 2u); // even for PSMT8
    EMBER_CHECK_EQ(gs::texture_buffer_width(gs::Psm::T4, 64), 2u); // and PSMT4
    EMBER_CHECK_EQ(gs::texture_buffer_width(gs::Psm::Ct16, 64), 1u);
    EMBER_CHECK_EQ(gs::texture_buffer_width(gs::Psm::Ct32, 32), 1u);
    EMBER_CHECK_EQ(gs::texture_qwords(gs::Psm::T8, 512, 512), 512u * 512u / 16u);
    EMBER_CHECK_EQ(gs::texture_qwords(gs::Psm::T4, 128, 128), 128u * 128u / 32u);
    EMBER_CHECK_EQ(gs::texture_qwords(gs::Psm::Ct16, 64, 64), 64u * 64u / 8u);
}

// The footprint is the highest block any texel lands in, plus one, as the GS memory model
// (assets/decode/gs_swizzle.hpp, checked against the GS) addresses them: every format, every power
// of two from 8 to 512 each way.
EMBER_TEST(Vram, FootprintsMatchTheGsMemoryModel)
{
    struct Format
    {
        gs::Psm psm;
        assets::decode::GsPsm model;
    };
    constexpr Format kFormats[] = {
        { gs::Psm::Ct32, assets::decode::GsPsm::Ct32 },
        { gs::Psm::Ct16, assets::decode::GsPsm::Ct16 },
        { gs::Psm::T8, assets::decode::GsPsm::T8 },
        { gs::Psm::T4, assets::decode::GsPsm::T4 },
    };

    u32 mismatches = 0;
    for (const Format& format : kFormats)
    {
        for (u32 width = 8; width <= 512; width *= 2)
        {
            for (u32 height = 8; height <= 512; height *= 2)
            {
                const u32 bw = gs::texture_buffer_width(format.psm, width);
                // A block's texels share its number: one texel a block is every block.
                const u32 step_x = assets::decode::gs_block_width(format.model);
                const u32 step_y = assets::decode::gs_block_height(format.model);
                u32 highest = 0;
                for (u32 y = 0; y < height; y += step_y)
                {
                    for (u32 x = 0; x < width; x += step_x)
                    {
                        const u32 block = assets::decode::gs_block_number(format.model, x, y, 0, bw);
                        highest = block > highest ? block : highest;
                    }
                }
                const u32 footprint = gs::texture_footprint_blocks(format.psm, width, height);
                if (footprint != highest + 1)
                {
                    ++mismatches;
                    EMBER_CHECK_EQ(footprint, highest + 1);
                }
            }
        }
    }
    EMBER_CHECK_EQ(mismatches, 0u);
}

// ------------------------------------------------------------------------------------------------
// Allocator

EMBER_TEST(Vram, AllocatorBestFitAlignsAndCoalesces)
{
    vram::Allocator arena;
    EMBER_REQUIRE(arena.init(8, mem::Tag::Tests));
    arena.reset(0, 256);

    u32 a = 0;
    u32 b = 0;
    u32 c = 0;
    EMBER_REQUIRE(arena.take(10, vram::Granularity::Block, false, a));
    EMBER_CHECK_EQ(a, 0u);
    EMBER_REQUIRE(arena.take(32, vram::Granularity::Page, false, b));
    EMBER_CHECK_EQ(b, 32u); // aligned: blocks 10-31 stay free below it

    // Best fit: 22 blocks go into [10, 32), the smallest range that holds them.
    EMBER_REQUIRE(arena.take(22, vram::Granularity::Block, false, c));
    EMBER_CHECK_EQ(c, 10u);
    EMBER_CHECK_EQ(arena.used_blocks(), 64u);
    EMBER_CHECK_EQ(arena.largest_free_blocks(), 192u);

    // From the top: the highest page.
    u32 top = 0;
    EMBER_REQUIRE(arena.take(32, vram::Granularity::Page, true, top));
    EMBER_CHECK_EQ(top, 224u);

    // Nothing that large is left: no change.
    u32 none = 0;
    EMBER_CHECK(!arena.take(200, vram::Granularity::Block, false, none));
    EMBER_CHECK_EQ(arena.used_blocks(), 96u);

    // Giving back joins neighbours on both sides.
    arena.give(c, 22);
    arena.give(a, 10);
    arena.give(b, 32);
    EMBER_REQUIRE(arena.free_ranges().size() == 1u);
    EMBER_CHECK_EQ(arena.free_ranges()[0].begin, 0u);
    EMBER_CHECK_EQ(arena.free_ranges()[0].count, 224u);
    EMBER_CHECK_EQ(arena.peak_blocks(), 96u);

    vram::Allocator copy;
    EMBER_REQUIRE(copy.init(8, mem::Tag::Tests));
    copy.copy_from(arena);
    EMBER_CHECK_EQ(copy.used_blocks(), 32u);
    EMBER_CHECK_EQ(copy.largest_free_blocks(), 224u);
}

// ------------------------------------------------------------------------------------------------
// UsePlan

EMBER_TEST(Vram, UsePlanNextUses)
{
    // Uses A B A C B (A=0, B=1, C=2); D=3 is never used.
    vram::UsePlan plan;
    EMBER_REQUIRE(plan.init(16, 4, mem::Tag::Tests));
    plan.begin(4);
    const u32 uses[] = { 0, 1, 0, 2, 1 };
    for (const u32 use : uses)
    {
        EMBER_REQUIRE(plan.add(use));
    }

    // Drawing use 0 (A): linked on the first ask.
    EMBER_CHECK(!plan.linked());
    EMBER_CHECK_EQ(plan.next_use(0), 2u);
    EMBER_CHECK(plan.linked());
    EMBER_CHECK_EQ(plan.next_use(1), 1u);
    EMBER_CHECK_EQ(plan.next_use(2), 3u);
    EMBER_CHECK_EQ(plan.next_use(3), vram::UsePlan::kNever);

    plan.advance(); // drawing use 1 (B)
    EMBER_CHECK_EQ(plan.next_use(1), 4u);
    plan.advance(); // drawing use 2 (A), its last: past the end, to 5 + its first (0)
    EMBER_CHECK_EQ(plan.next_use(0), 5u);
    EMBER_CHECK_EQ(plan.next_use(2), 3u);
    plan.advance();
    plan.advance(); // drawing use 4 (B), its last: 5 + 1
    EMBER_CHECK_EQ(plan.next_use(1), 6u);

    // Linked late, at use 2: the same answers.
    plan.begin(4);
    for (const u32 use : uses)
    {
        plan.add(use);
    }
    plan.advance();
    plan.advance();
    EMBER_CHECK_EQ(plan.current(), 0u);
    EMBER_CHECK_EQ(plan.next_use(0), 5u);
    EMBER_CHECK_EQ(plan.next_use(1), 4u);
    EMBER_CHECK_EQ(plan.next_use(2), 3u);
}

// ------------------------------------------------------------------------------------------------
// TextureCache

EMBER_TEST(Vram, CacheKeepsResidentTextures)
{
    Cache c{ 2, 64 };

    {
        List l;
        c.cache.begin_frame();
        c.cache.plan_use(0);
        c.cache.plan_use(1);
        c.cache.commit(l.list);
        EMBER_CHECK_EQ(c.cache.bind(l.list, 0).block, 0u);
        EMBER_CHECK_EQ(c.cache.bind(l.list, 1).block, 16u);
        EMBER_CHECK_EQ(c.cache.stats().uploads, 2u);
        EMBER_CHECK_EQ(count_refs(l.list.close()), 2u);
    }

    // The next frame finds both where they were and uploads nothing.
    List l;
    c.cache.begin_frame();
    c.cache.plan_use(1);
    c.cache.plan_use(0);
    c.cache.commit(l.list);
    EMBER_CHECK_EQ(c.cache.bind(l.list, 1).block, 16u);
    EMBER_CHECK_EQ(c.cache.bind(l.list, 0).block, 0u);
    EMBER_CHECK_EQ(c.cache.stats().uploads, 0u);
    EMBER_CHECK_EQ(c.cache.stats().resident_blocks, 32u);
    EMBER_CHECK_EQ(count_refs(l.list.close()), 0u);
}

EMBER_TEST(Vram, CacheEvictsUnplannedThenRepacks)
{
    // Textures 0, 1, 2 and 4 of 16 blocks; 3 of 32 (a page, so page-aligned).
    Cache c{ 5, 64 };
    c.cache.remove(3);
    c.cache.add(3, fake_image(32));

    // Frame 1: 0, 1, 2 and 4 fill the arena (at 0, 16, 32 and 48).
    const u32 first[] = { 0, 1, 2, 4 };
    {
        List l;
        c.cache.begin_frame();
        for (const u32 t : first)
        {
            c.cache.plan_use(t);
        }
        c.cache.commit(l.list);
        for (const u32 t : first)
        {
            c.cache.bind(l.list, t);
        }
        l.list.close();
    }

    // Frame 2 wants 1, 2 and the page texture. With 0 and 4 gone, the free blocks are 0-15 and
    // 48-63: no aligned page around 1 and 2, so the arena repacks: 1 at 0, 2 at 16, 3 at 32.
    {
        List l;
        c.cache.begin_frame();
        c.cache.plan_use(1);
        c.cache.plan_use(2);
        c.cache.plan_use(3);
        c.cache.commit(l.list);
        EMBER_CHECK_EQ(c.cache.stats().repacks, 1u);
        EMBER_CHECK_EQ(c.cache.stats().evictions, 4u);
        EMBER_CHECK_EQ(c.cache.bind(l.list, 1).block, 0u);
        EMBER_CHECK_EQ(c.cache.bind(l.list, 2).block, 16u);
        EMBER_CHECK_EQ(c.cache.bind(l.list, 3).block, 32u);
        EMBER_CHECK(!c.cache.resident(0) && !c.cache.resident(4));
        l.list.close();
    }

    // Frame 3 wants 0 and 4: the plan fits once the unplanned leave (no repack).
    List l;
    c.cache.begin_frame();
    c.cache.plan_use(0);
    c.cache.plan_use(4);
    c.cache.plan_use(1);
    c.cache.commit(l.list);
    EMBER_CHECK_EQ(c.cache.stats().repacks, 0u);
    EMBER_CHECK(c.cache.resident(1) && c.cache.resident(0) && c.cache.resident(4));
    EMBER_CHECK(!c.cache.resident(3));
    l.list.close();
}

EMBER_TEST(Vram, CacheOverflowEvictsTheFurthestNextUse)
{
    // An arena of two textures; the frame draws 0 1 2 0 2 1: an overflow.
    Cache c{ 3, 32 };
    List l;
    c.cache.begin_frame();
    const u32 draws[] = { 0, 1, 2, 0, 2, 1 };
    for (const u32 t : draws)
    {
        c.cache.plan_use(t);
    }
    c.cache.commit(l.list);
    EMBER_CHECK_EQ(c.cache.stats().overflows, 1u);
    EMBER_CHECK_EQ(c.cache.stats().uploads, 2u); // 0 and 1; 2 comes when it is drawn

    // Drawing 2: 0 is next drawn at use 3, 1 at use 5, so 1 goes.
    EMBER_CHECK(c.cache.bind(l.list, 0).resident);
    EMBER_CHECK(c.cache.bind(l.list, 1).resident);
    EMBER_CHECK_EQ(c.cache.bind(l.list, 2).block, 16u);
    EMBER_CHECK(c.cache.resident(0) && !c.cache.resident(1));

    // 0 and 2 are resident for their draws.
    EMBER_CHECK_EQ(c.cache.bind(l.list, 0).block, 0u);
    EMBER_CHECK_EQ(c.cache.bind(l.list, 2).block, 16u);

    // Drawing 1: past their last uses, 0 ranks by its first use (6 + 0), 2 by its (6 + 2): 2 goes.
    EMBER_CHECK_EQ(c.cache.bind(l.list, 1).block, 16u);
    EMBER_CHECK(c.cache.resident(0) && !c.cache.resident(2));

    EMBER_CHECK_EQ(c.cache.stats().uploads, 4u);
    EMBER_CHECK_EQ(c.cache.stats().pass_evictions, 2u);
    EMBER_CHECK_EQ(c.cache.stats().fallbacks, 0u);

    // A FLUSHA before the commit's uploads and before each mid-frame one: an upload must wait for
    // the draws before it, whose blocks it takes.
    EMBER_CHECK_EQ(count_flushes(l.list.close()), 3u);
}

EMBER_TEST(Vram, BindKeepsThePinnedTexture)
{
    // An arena of two textures. Draw A uses 2; draw B uses 0, then 1 with 0 pinned (a material's
    // colour map while its normal map binds). The commit uploads 2 and 0.
    Cache c{ 3, 32 };
    List l;
    c.cache.begin_frame();
    c.cache.plan_use(2);
    c.cache.plan_use(0);
    c.cache.plan_use(1);
    c.cache.commit(l.list);
    EMBER_REQUIRE(c.cache.resident(2) && c.cache.resident(0));

    EMBER_CHECK(c.cache.bind(l.list, 2).resident);
    const vram::Placement colour = c.cache.bind(l.list, 0);

    // Binding 1: past their last uses, 0's next use (the next frame's second) is further than 2's,
    // so Belady alone would take 0, which draw B is about to read. Pinned, 2 goes instead.
    const u32 pinned[] = { 0 };
    const vram::Placement normal = c.cache.bind(l.list, 1, pinned);
    EMBER_CHECK(colour.resident && normal.resident);
    EMBER_CHECK(c.cache.resident(0) && c.cache.resident(1) && !c.cache.resident(2));
    EMBER_CHECK(normal.block != colour.block);
    EMBER_CHECK_EQ(c.cache.stats().fallbacks, 0u);
    l.list.close();
}

EMBER_TEST(Vram, CacheFallsBackWhenATextureNeverFits)
{
    Cache c{ 1, 64 };
    c.cache.remove(0);
    c.cache.add(0, fake_image(80)); // larger than the arena

    List l;
    c.cache.begin_frame();
    c.cache.plan_use(0);
    c.cache.commit(l.list);
    EMBER_CHECK(!c.cache.bind(l.list, 0).resident);
    EMBER_CHECK_EQ(c.cache.stats().fallbacks, 1u);
    l.list.close();
}

EMBER_TEST(Vram, CacheResetForgetsResidency)
{
    Cache c{ 2, 64 };
    {
        List l;
        c.cache.begin_frame();
        c.cache.plan_use(0);
        c.cache.commit(l.list);
        c.cache.bind(l.list, 0);
        l.list.close();
    }
    EMBER_CHECK(c.cache.resident(0));

    // A mode restart: a new arena, nothing resident; the next frame uploads again.
    c.cache.reset(32, 128);
    EMBER_CHECK(!c.cache.resident(0));
    EMBER_CHECK_EQ(c.cache.arena().used_blocks(), 0u);

    List l;
    c.cache.begin_frame();
    c.cache.plan_use(0);
    c.cache.commit(l.list);
    EMBER_CHECK_EQ(c.cache.bind(l.list, 0).block, 32u);
    EMBER_CHECK_EQ(c.cache.stats().uploads, 1u);
    l.list.close();

    // Removing a resident texture gives its blocks back.
    c.cache.remove(0);
    EMBER_CHECK_EQ(c.cache.arena().used_blocks(), 0u);
}

EMBER_TEST(Vram, UploadChainShape)
{
    // One image of 32767 + 100 qwords: two IMAGE chunks, FLUSHA first and TEXFLUSH last.
    vram::TextureCache cache;
    EMBER_REQUIRE(cache.init(2, 8, mem::Tag::Tests));
    cache.reset(0, gs::kVramBlocks);

    vram::TextureImage image;
    image.pixels = { s_pixels, gs::kMaxGifLoops + 100 };
    image.psm = gs::Psm::T8;
    image.width = 512;
    image.height = 1024;
    image.buffer_width = 8;
    image.footprint = 64 * gs::kBlocksPerPage;
    cache.add(0, image);

    List l;
    cache.begin_frame();
    cache.plan_use(0);
    cache.commit(l.list);
    const u32 block = cache.bind(l.list, 0).block;

    Tag tags[16];
    const u32 count = read_tags(l.list.close(), tags, 16);
    EMBER_REQUIRE(count >= 7);

    EMBER_CHECK_EQ(tags[0].vif0, vif::kFlushA);

    // The setup: A+D of four registers, then the first IMAGE tag (no EOP).
    EMBER_CHECK_EQ(tags[1].id, kCnt);
    EMBER_CHECK_EQ(tags[1].vif1, vif::direct(6));
    EMBER_CHECK_EQ(tags[1].payload[1].dw[0], gs::bitbltbuf(0, 0, gs::Psm::T8, block, 8, gs::Psm::T8));
    EMBER_CHECK_EQ(tags[1].payload[1].dw[1], static_cast<u64>(gs::Reg::BitBltBuf));
    EMBER_CHECK_EQ(tags[1].payload[3].dw[0], gs::trxreg(512, 1024));
    EMBER_CHECK_EQ(tags[1].payload[5].dw[0], gs::image_tag(gs::kMaxGifLoops, false).lo);

    // The first chunk REF'd in place.
    EMBER_CHECK_EQ(tags[2].id, kRef);
    EMBER_CHECK_EQ(tags[2].qwords, gs::kMaxGifLoops);
    EMBER_CHECK_EQ(tags[2].address, dma::dma_address(s_pixels));
    EMBER_CHECK_EQ(tags[2].vif1, vif::direct(gs::kMaxGifLoops));

    // The second chunk's IMAGE tag ends the packet, then its REF.
    EMBER_CHECK_EQ(tags[3].vif1, vif::direct(1));
    EMBER_CHECK_EQ(tags[3].payload[0].dw[0], gs::image_tag(100, true).lo);
    EMBER_CHECK_EQ(tags[4].id, kRef);
    EMBER_CHECK_EQ(tags[4].qwords, 100u);
    EMBER_CHECK_EQ(tags[4].address, dma::dma_address(s_pixels + gs::kMaxGifLoops));

    // TEXFLUSH.
    EMBER_CHECK_EQ(tags[5].vif1, vif::direct(2));
    EMBER_CHECK_EQ(tags[5].payload[1].dw[1], static_cast<u64>(gs::Reg::TexFlush));
    cache.shutdown();
}

EMBER_TEST(Vram, CookedUploadSendsEachRect)
{
    // A cooked image of 33 blocks: a page as one 64 x 32 rect, then one block as an 8 x 8 one. Each
    // rect is its own setup (PSMCT32 at DBW 1, its block past the placement) and IMAGE tag, its
    // words REF'd; the last tag ends the packet.
    static const assets::TextureRect s_rects[2] = { { 0, 0, 0, 64, 32, 0 }, { 32, 0, 0, 8, 8, 512 } };

    vram::TextureCache cache;
    EMBER_REQUIRE(cache.init(2, 8, mem::Tag::Tests));
    cache.reset(7, gs::kVramBlocks); // a placement off block 0

    vram::TextureImage image;
    image.pixels = { s_pixels, 528 };
    image.rects = s_rects;
    image.psm = gs::Psm::T8;
    image.width = 128;
    image.height = 64;
    image.buffer_width = 2;
    image.footprint = 33;
    cache.add(0, image);

    List l;
    cache.begin_frame();
    cache.plan_use(0);
    cache.commit(l.list);
    const u32 block = cache.bind(l.list, 0).block;
    EMBER_CHECK(block != 0);

    Tag tags[16];
    const u32 count = read_tags(l.list.close(), tags, 16);
    EMBER_REQUIRE(count >= 6);
    EMBER_CHECK_EQ(tags[0].vif0, vif::kFlushA);

    for (u32 r = 0; r < 2; ++r)
    {
        const Tag& setup = tags[1 + r * 2];
        const Tag& words = tags[2 + r * 2];
        const assets::TextureRect& rect = s_rects[r];
        const u32 qwords = static_cast<u32>(rect.width) * rect.height / 4;

        EMBER_CHECK_EQ(setup.id, kCnt);
        EMBER_CHECK_EQ(setup.vif1, vif::direct(6));
        EMBER_CHECK_EQ(setup.payload[1].dw[0],
                       gs::bitbltbuf(0, 0, gs::Psm::Ct32, block + rect.block, 1, gs::Psm::Ct32));
        EMBER_CHECK_EQ(setup.payload[2].dw[0], gs::trxpos(0, 0, rect.x, rect.y));
        EMBER_CHECK_EQ(setup.payload[3].dw[0], gs::trxreg(rect.width, rect.height));
        EMBER_CHECK_EQ(setup.payload[5].dw[0], gs::image_tag(qwords, r == 1).lo);

        EMBER_CHECK_EQ(words.id, kRef);
        EMBER_CHECK_EQ(words.qwords, qwords);
        EMBER_CHECK_EQ(words.address, dma::dma_address(s_pixels + rect.qword_offset));
        EMBER_CHECK_EQ(words.vif1, vif::direct(qwords));
    }

    EMBER_CHECK_EQ(tags[5].payload[1].dw[1], static_cast<u64>(gs::Reg::TexFlush));
    cache.shutdown();
}
