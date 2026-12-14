// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display_list_tests.cpp
// Brief: dma::DisplayList and its fences (engine/ps2/gfx/dma/) on both platforms, with a memcpy
//        standing in for the fromSPR drain: a frame's chain shape and terminator, drains at half
//        boundaries keeping the ring in order, ring restarts, the largest commands, empty DIRECT
//        blocks, fence counting. On PS2 a chain built through the real scratchpad and channel 8 is
//        compared with the memcpy build.
// ================================================================================================

#include "ember/engine/debug/gpu_decode.hpp"
#include "ember/engine/ps2/gfx/dma/display_list.hpp"
#include "ember/engine/ps2/gfx/dma/fence.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2
    #include "ember/engine/ps2/gfx/dma/frames.hpp"

    #include <kernel.h> // SyncDCache
#endif                  // EMBER_PLATFORM_PS2

#include <cstring>

using namespace ember;
using namespace ember::gfx;

namespace
{

constexpr u32 kRingQwords = 2048;

alignas(64) static Qword s_scratchpad[1024]; // two 8 KiB halves, as the console's
alignas(64) static Qword s_ring[kRingQwords];

// The memcpy drain, and how many qwords it moved.
static u32 s_drained_qwords = 0;

void memcpy_start(void* /*user*/, const Qword* half, u32 qwords, Qword* destination)
{
    std::memcpy(destination, half, static_cast<usize>(qwords) * 16);
    s_drained_qwords += qwords;
}

void memcpy_wait(void* /*user*/) {}

dma::DrainHook memcpy_drain()
{
    dma::DrainHook hook;
    hook.start = &memcpy_start;
    hook.wait = &memcpy_wait;
    return hook;
}

// The restart hook as dma::Frames runs it, minus the kick: close, then restart the ring.
struct Restarts
{
    dma::DisplayList* list = nullptr;
    u32 count = 0;
    u32 closed_at[8] = {}; // ring qwords used when each restart closed the chain
};

void restart(void* user)
{
    Restarts& restarts = *static_cast<Restarts*>(user);
    restarts.list->close();
    if (restarts.count < 8)
    {
        restarts.closed_at[restarts.count] = restarts.list->ring_used_qwords();
    }
    ++restarts.count;
    restarts.list->restart_ring();
}

u32 tag_id(const Qword& tag)
{
    return static_cast<u32>(tag.dw[0] >> 28) & 7u;
}

u32 tag_qwords(const Qword& tag)
{
    return static_cast<u32>(tag.dw[0]) & 0xFFFFu;
}

constexpr u32 kCnt = 1;
constexpr u32 kRef = 3;
constexpr u32 kEnd = 7;

std::span<const u32> words(const Qword* qwords, u32 count)
{
    return { static_cast<const u32*>(static_cast<const void*>(qwords)), static_cast<usize>(count) * 4 };
}

// A frame's worth of commands: a DIRECT block, an unpack with a pattern, an MSCAL.
void build_frame(dma::DisplayList& list, u32 seed)
{
    gs::GifWriter writer = list.begin_direct(8);
    writer.begin_ad();
    writer.set(gs::Reg::PrModeCont, gs::prmodecont(true));
    writer.set(gs::Reg::ColClamp, gs::colclamp(true));
    writer.end_ad();
    list.end_direct(writer);

    const std::span<Qword> data = list.unpack(vif::UnpackFormat::V4_32, 4, 10, vif::stcycl(1, 1));
    for (u32 i = 0; i < data.size(); ++i)
    {
        data[i].sw[0] = seed + i;
        data[i].sw[1] = seed * 3;
        data[i].sw[2] = i;
        data[i].sw[3] = 0xC0FFEE00u + i;
    }

    list.mscal(0);
}

} // namespace

// ---- The chain --------------------------------------------------------------------------------

EMBER_TEST(DisplayList, FrameChainShape)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });

    dma::ChainRing ring{ s_ring };
    list.begin(ring);
    build_frame(list, 100);
    const Qword* const chain = list.close();

    EMBER_CHECK(chain == s_ring);
    EMBER_CHECK(!list.has_chain());

    // CNT (DIRECT: A+D tag + 2) | CNT (UNPACK 4) + 4 | CNT (MSCAL) | CNT (FLUSH, DIRECT 2) + 2 | END
    const u32 used = list.ring_used_qwords();
    EMBER_CHECK_EQ(used, 4u + 5u + 1u + 3u + 1u);

    EMBER_CHECK_EQ(tag_id(chain[0]), kCnt);
    EMBER_CHECK_EQ(tag_qwords(chain[0]), 3u);
    EMBER_CHECK_EQ(chain[0].sw[3], vif::direct(3));

    // The DIRECT block is one GIF packet that ends with EOP.
    const debug::gpu::GifPacketInfo gif = debug::gpu::walk_gif_packet(words(chain + 1, 3), false);
    EMBER_CHECK(gif.end == debug::gpu::GifEnd::Complete);
    EMBER_CHECK_EQ(gif.packets, 1u);

    EMBER_CHECK_EQ(tag_id(chain[4]), kCnt);
    EMBER_CHECK_EQ(tag_qwords(chain[4]), 4u);
    EMBER_CHECK_EQ(chain[4].sw[2], vif::stcycl(1, 1));
    EMBER_CHECK_EQ(chain[4].sw[3], vif::unpack(vif::UnpackFormat::V4_32, 4, 10));
    EMBER_CHECK_EQ(chain[5].sw[0], 100u);
    EMBER_CHECK_EQ(chain[8].sw[3], 0xC0FFEE03u);

    EMBER_CHECK_EQ(tag_qwords(chain[9]), 0u);
    EMBER_CHECK_EQ(chain[9].sw[3], vif::mscal(0));

    // The terminator: FLUSH and a FINISH over PATH2, then END.
    EMBER_CHECK_EQ(tag_qwords(chain[10]), 2u);
    EMBER_CHECK_EQ(chain[10].sw[2], vif::kFlush);
    EMBER_CHECK_EQ(chain[10].sw[3], vif::direct(2));
    EMBER_CHECK_EQ(chain[12].dw[1], static_cast<u64>(gs::Reg::Finish));
    const debug::gpu::GifPacketInfo finish = debug::gpu::walk_gif_packet(words(chain + 11, 2), false);
    EMBER_CHECK(finish.end == debug::gpu::GifEnd::Complete);
    EMBER_CHECK_EQ(tag_id(chain[13]), kEnd);

    // The dumps' trail walks it to the END, past the MSCAL.
    debug::gpu::ChainTrail trail;
    debug::gpu::walk_chain_trail(words(chain, used), dma::dma_address(chain), used - 1, 16, trail);
    EMBER_CHECK(trail.stopped == nullptr);
    EMBER_CHECK_EQ(trail.walked, 5u);
    EMBER_CHECK_EQ(trail.last_mscal, 0);
}

EMBER_TEST(DisplayList, EmptyDirectEmitsNothing)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });

    dma::ChainRing ring{ s_ring };
    list.begin(ring);
    {
        gs::GifWriter writer = list.begin_direct(16);
        list.end_direct(writer);
    }
    EMBER_CHECK(!list.has_chain());
    EMBER_CHECK(!list.in_direct());

    list.flush();
    const Qword* const chain = list.close();
    EMBER_CHECK_EQ(chain[0].sw[2], vif::kFlush);
    EMBER_CHECK_EQ(list.ring_used_qwords(), 1u + dma::DisplayList::kTerminatorQwords);
}

EMBER_TEST(DisplayList, REFsAndMicroprograms)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });

    // 300 instructions: an MPG of 256, then one of 44.
    alignas(16) static Qword code[150];
    dma::ChainRing ring{ s_ring };
    list.begin(ring);
    list.mpg_upload(4, code);
    const Qword* const chain = list.close();

    EMBER_CHECK_EQ(tag_id(chain[0]), kRef);
    EMBER_CHECK_EQ(tag_qwords(chain[0]), 128u);
    EMBER_CHECK_EQ(chain[0].sw[3], vif::mpg(256, 4));
    EMBER_CHECK_EQ(static_cast<u32>(chain[0].dw[0] >> 32), dma::dma_address(code));
    EMBER_CHECK_EQ(tag_qwords(chain[1]), 22u);
    EMBER_CHECK_EQ(chain[1].sw[3], vif::mpg(44, 260));
    EMBER_CHECK_EQ(static_cast<u32>(chain[1].dw[0] >> 32), dma::dma_address(&code[128]));
}

// ---- Halves and drains ------------------------------------------------------------------------

// With a 16-qword half, 11-qword commands cannot share one: each drains the half before it, and the
// ring holds them back to back, in order.
EMBER_TEST(DisplayList, HalvesDrainInOrder)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init({ s_scratchpad, 32 }, memcpy_drain(), { &restart, &restarts });

    s_drained_qwords = 0;
    dma::ChainRing ring{ s_ring };
    list.begin(ring);

    constexpr u32 kCommands = 9;
    for (u32 c = 0; c < kCommands; ++c)
    {
        const std::span<Qword> data = list.unpack(vif::UnpackFormat::V4_32, 10, 0);
        for (u32 i = 0; i < 10; ++i)
        {
            data[i].sw[0] = c * 100 + i;
        }
    }
    list.close();

    // Each command after the first drains the half before it; the terminator (4 qwords) shares the
    // last command's half, which close() drains.
    EMBER_CHECK_EQ(list.counters().spr_drains, kCommands);
    EMBER_CHECK_EQ(s_drained_qwords, list.ring_used_qwords());
    EMBER_CHECK_EQ(list.ring_used_qwords(), kCommands * 11 + dma::DisplayList::kTerminatorQwords);

    u32 bad = 0;
    for (u32 c = 0; c < kCommands; ++c)
    {
        const Qword* const tag = s_ring + c * 11;
        bad += tag_id(*tag) == kCnt && tag_qwords(*tag) == 10 ? 0u : 1u;
        for (u32 i = 0; i < 10; ++i)
        {
            bad += tag[1 + i].sw[0] == c * 100 + i ? 0u : 1u;
        }
    }
    EMBER_CHECK_EQ(bad, 0u);
}

// A ring too small for the frame kicks (here: closes) and restarts at offset 0, never past its end.
EMBER_TEST(DisplayList, FullRingRestarts)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });

    constexpr u32 kSmallRing = 64;
    dma::ChainRing ring{ { s_ring, kSmallRing } };
    list.begin(ring);

    for (u32 c = 0; c < 10; ++c)
    {
        list.unpack(vif::UnpackFormat::V4_32, 10, 0);
    }
    list.close();

    // 64 qwords hold five 11-qword commands and the terminator (59), not six (70): restarts after
    // the fifth and the tenth would overflow, the tenth fits after the first restart's five.
    EMBER_CHECK_EQ(restarts.count, 1u);
    EMBER_CHECK_EQ(list.counters().ring_restarts, 1u);
    EMBER_CHECK_EQ(restarts.closed_at[0], 5u * 11u + dma::DisplayList::kTerminatorQwords);
    EMBER_CHECK_EQ(list.ring_used_qwords(), 5u * 11u + dma::DisplayList::kTerminatorQwords);
    EMBER_CHECK(list.counters().peak_ring_bytes <= kSmallRing * 16);
}

// Every reservation leaves the terminator's room: 58 qwords take four 11-qword commands and the
// terminator (48), and a fifth would fit only without it (55 + 4 = 59).
EMBER_TEST(DisplayList, RestartsLeaveTheTerminatorRoom)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });

    dma::ChainRing ring{ { s_ring, 58 } };
    list.begin(ring);
    for (u32 c = 0; c < 10; ++c)
    {
        list.unpack(vif::UnpackFormat::V4_32, 10, 0);
    }
    list.close();

    EMBER_CHECK_EQ(restarts.count, 2u);
    EMBER_CHECK_EQ(restarts.closed_at[0], 4u * 11u + dma::DisplayList::kTerminatorQwords);
    EMBER_CHECK_EQ(restarts.closed_at[1], 4u * 11u + dma::DisplayList::kTerminatorQwords);
    EMBER_CHECK_EQ(list.ring_used_qwords(), 2u * 11u + dma::DisplayList::kTerminatorQwords);
}

// The largest DIRECT and UNPACK a half takes, which also leave the terminator room.
EMBER_TEST(DisplayList, LargestCommandsFit)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });

    dma::ChainRing ring{ s_ring };
    list.begin(ring);

    {
        gs::GifWriter writer = list.begin_direct(511);
        writer.begin_ad();
        for (u32 i = 0; i < 510; ++i)
        {
            writer.set(gs::Reg::PrModeCont, gs::prmodecont(true));
        }
        writer.end_ad();
        list.end_direct(writer);
    }
    const std::span<Qword> unpacked = list.unpack(vif::UnpackFormat::V4_32, vif::kMaxUnpackVectors, 0);
    EMBER_CHECK_EQ(unpacked.size(), static_cast<usize>(vif::kMaxUnpackVectors));

    list.close();
    EMBER_CHECK_EQ(restarts.count, 0u);
    EMBER_CHECK_EQ(list.ring_used_qwords(), 512u + 257u + dma::DisplayList::kTerminatorQwords);
}

// Chains in one ring follow each other: the second starts where the first ended.
EMBER_TEST(DisplayList, ChainsFollowInOneRing)
{
    dma::DisplayList list;
    Restarts restarts{ &list };
    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });

    dma::ChainRing ring{ s_ring };
    list.begin(ring);
    list.flush();
    const Qword* const first = list.close();
    list.mscal(8);
    const Qword* const second = list.close();

    EMBER_CHECK(first == s_ring);
    EMBER_CHECK(second == s_ring + 1 + dma::DisplayList::kTerminatorQwords);
    EMBER_CHECK_EQ(second[0].sw[3], vif::mscal(8));
}

// ---- Fences -----------------------------------------------------------------------------------

EMBER_TEST(DisplayList, FencesCountChains)
{
    dma::FenceCounter fences;
    EMBER_CHECK_EQ(fences.open(), 1u);
    EMBER_CHECK(fences.done(0));
    EMBER_CHECK(!fences.done(1));

    fences.kicked(); // chain 1 in flight
    EMBER_CHECK(fences.in_flight());
    EMBER_CHECK(!fences.done(1));
    EMBER_CHECK_EQ(fences.open(), 2u);

    fences.kicked(); // chain 2: the kick waited for chain 1
    EMBER_CHECK(fences.done(1));
    EMBER_CHECK(!fences.done(2));

    fences.idle(); // chain 2 waited for
    EMBER_CHECK(fences.done(2));
    EMBER_CHECK(!fences.done(3));
    EMBER_CHECK_EQ(fences.kicks(), 2u);
}

// ---- The console's scratchpad -----------------------------------------------------------------

#if EMBER_PLATFORM_PS2

alignas(64) static Qword s_other_ring[kRingQwords];

// The same frame through the scratchpad and the fromSPR DMA: the ring, read past the D-cache,
// matches the memcpy build qword for qword.
EMBER_TEST(DisplayList, ScratchpadDrainMatchesMemcpy)
{
    dma::DisplayList list;
    Restarts restarts{ &list };

    // Dirty lines over the ring would land on the DMA'd chain when written back.
    u8* const begin = static_cast<u8*>(static_cast<void*>(s_other_ring));
    SyncDCache(begin, begin + sizeof(s_other_ring));

    list.init(dma::scratchpad(), dma::scratchpad_drain(), { &restart, &restarts });
    dma::ChainRing hardware{ s_other_ring };
    list.begin(hardware);
    for (u32 frame = 0; frame < 190; ++frame) // 1,900 qwords: several halves, one ring
    {
        build_frame(list, frame);
    }
    list.close();
    const u32 used = list.ring_used_qwords();
    EMBER_CHECK(list.counters().spr_drains >= 4);

    list.init(s_scratchpad, memcpy_drain(), { &restart, &restarts });
    dma::ChainRing reference{ s_ring };
    list.begin(reference);
    for (u32 frame = 0; frame < 190; ++frame)
    {
        build_frame(list, frame);
    }
    list.close();
    EMBER_CHECK_EQ(list.ring_used_qwords(), used);

    const auto* const uncached =
        reinterpret_cast<const volatile u32*>(reinterpret_cast<usize>(s_other_ring) | 0x20000000u);
    const u32* const expected = static_cast<const u32*>(static_cast<const void*>(s_ring));
    u32 mismatches = 0;
    for (u32 i = 0; i < used * 4; ++i)
    {
        mismatches += uncached[i] == expected[i] ? 0u : 1u;
    }
    EMBER_CHECK_EQ(mismatches, 0u);
    EMBER_CHECK_EQ(restarts.count, 0u);
}

#endif // EMBER_PLATFORM_PS2
