// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gs_swizzle_tests.cpp
// Brief: The GS memory model (assets/decode/gs_swizzle.hpp): against ember-gs's vectors (the same
//        images must make the same bytes in Rust and C++), round trips, a page's pixels reaching
//        each unit once, and on the PS2 against the GS itself: images uploaded through an IMAGE
//        transfer and read back as raw blocks must be what the model says the GS stores.
// ================================================================================================

#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2
    #include "ember/engine/ps2/gfx/gs/device.hpp"
    #include "ember/engine/qword.hpp"
#endif

#include <cstring>

using namespace ember;
using namespace ember::assets::decode;

namespace
{

constexpr GsPsm kFormats[] = { GsPsm::Ct32, GsPsm::Ct16, GsPsm::T8, GsPsm::T4 };

// ember-gs's tests::vector_value: the same expression in both languages.
u32 vector_value(GsPsm psm, u32 x, u32 y)
{
    const u32 v = (x * 7u) ^ (y * 13u) ^ (x * y);
    switch (psm)
    {
    case GsPsm::Ct32: return (v * 0x01010101u) ^ 0x80402010u;
    case GsPsm::Ct16: return (v * 0x0101u) & 0xFFFFu;
    case GsPsm::T8: return v & 0xFFu;
    case GsPsm::T4: return v & 0x0Fu;
    }
    return 0;
}

// Linear texels of vector_value, as an IMAGE transfer carries them.
mem::UniquePtr<u8[]> pattern(GsPsm psm, u32 width, u32 height)
{
    const usize bytes = linear_bytes(psm, width, height);
    mem::UniquePtr<u8[]> texels = mem::make_unique<u8[]>(mem::Tag::Tests, bytes, mem::Alignment::Align64);
    std::memset(texels.get(), 0, bytes);

    // Through a one-row encode: write_gs_pixel's sibling for linear data is encode/decode, so fill
    // by hand in the documented layout.
    for (u32 y = 0; y < height; ++y)
    {
        for (u32 x = 0; x < width; ++x)
        {
            const usize i = static_cast<usize>(y) * width + x;
            const u32 value = vector_value(psm, x, y);
            switch (psm)
            {
            case GsPsm::Ct32: std::memcpy(texels.get() + i * 4, &value, 4); break;
            case GsPsm::Ct16:
                texels[i * 2] = static_cast<u8>(value);
                texels[i * 2 + 1] = static_cast<u8>(value >> 8);
                break;
            case GsPsm::T8: texels[i] = static_cast<u8>(value); break;
            case GsPsm::T4: texels[i / 2] = static_cast<u8>(texels[i / 2] | (value << ((i & 1) * 4))); break;
            }
        }
    }
    return texels;
}

} // namespace

EMBER_TEST(GsSwizzle, MatchesTheRustVectors)
{
    // ember-gs's tests::the_shared_vectors: each format's one-page image of vector_value.
    constexpr u32 kHashes[] = { 0x8D06BFF1u, 0xA47B2C68u, 0x1E07F1C5u, 0xE176A1C5u };

    for (u32 f = 0; f < 4; ++f)
    {
        const GsPsm psm = kFormats[f];
        const u32 width = gs_page_width(psm);
        const u32 height = gs_page_height(psm);
        mem::UniquePtr<u8[]> texels = pattern(psm, width, height);

        u8 memory[kGsPageBlocks * kGsBlockBytes] = {};
        EMBER_REQUIRE(encode_level({ texels.get(), linear_bytes(psm, width, height) }, psm, 0, width / 64, width,
                                   height, memory));
        EMBER_CHECK_EQ(fnv1a32_bytes(memory, sizeof(memory)), kHashes[f]);
    }
}

EMBER_TEST(GsSwizzle, APageReachesEveryUnitOnce)
{
    for (const GsPsm psm : kFormats)
    {
        const u32 units_per_block = kGsBlockBytes * 8 / gs_bits_per_pixel(psm);
        u8 seen[kGsPageBlocks * kGsBlockBytes * 2] = {}; // a byte a unit: PSMT4 has 512 a block

        u32 doubled = 0;
        for (u32 y = 0; y < gs_page_height(psm); ++y)
        {
            for (u32 x = 0; x < gs_page_width(psm); ++x)
            {
                const u32 unit = gs_block_number(psm, x, y, 0, gs_page_width(psm) / 64) * units_per_block +
                                 gs_unit_in_block(psm, x, y);
                doubled += seen[unit]++ != 0 ? 1u : 0u;
            }
        }

        u32 missed = 0;
        for (u32 unit = 0; unit < kGsPageBlocks * units_per_block; ++unit)
        {
            missed += seen[unit] == 0 ? 1u : 0u;
        }
        EMBER_CHECK_EQ(doubled, 0u);
        EMBER_CHECK_EQ(missed, 0u);
    }
}

EMBER_TEST(GsSwizzle, RoundTripsAtAnyBlock)
{
    // 40 x 40 at block 3 of a 128-wide buffer: partial blocks, a page row and a base off the page.
    constexpr u32 kSize = 40;
    constexpr usize kMemoryBytes = 256 * kGsBlockBytes;
    mem::UniquePtr<u8[]> memory = mem::make_unique<u8[]>(mem::Tag::Tests, kMemoryBytes);

    for (const GsPsm psm : kFormats)
    {
        std::memset(memory.get(), 0, kMemoryBytes);
        mem::UniquePtr<u8[]> texels = pattern(psm, kSize, kSize);
        const usize bytes = linear_bytes(psm, kSize, kSize);
        mem::UniquePtr<u8[]> decoded = mem::make_unique<u8[]>(mem::Tag::Tests, bytes);

        EMBER_REQUIRE(encode_level({ texels.get(), bytes }, psm, 3, 2, kSize, kSize, { memory.get(), kMemoryBytes }));
        EMBER_REQUIRE(decode_level({ memory.get(), kMemoryBytes }, psm, 3, 2, kSize, kSize, { decoded.get(), bytes }));
        EMBER_CHECK(std::memcmp(texels.get(), decoded.get(), bytes) == 0);
    }
}

EMBER_TEST(GsSwizzle, RefusesWhatLiesOutside)
{
    u8 memory[kGsBlockBytes] = {};
    u32 value = 0;
    EMBER_CHECK(read_gs_pixel(memory, GsPsm::T8, 0, 2, 15, 15, value)); // block 0
    EMBER_CHECK(!read_gs_pixel(memory, GsPsm::T8, 0, 2, 16, 0, value)); // block 1
    EMBER_CHECK(!read_gs_pixel(memory, GsPsm::T8, 0, 0, 0, 0, value));  // no buffer width
    EMBER_CHECK(!write_gs_pixel(memory, GsPsm::Ct32, 1, 1, 0, 0, 7));

    u8 small[4] = {};
    EMBER_CHECK(!decode_level(memory, GsPsm::T8, 0, 2, 16, 16, small)); // out too small
}

#if EMBER_PLATFORM_PS2

// What the GS stores is the judge (rust-tools.md): images uploaded the way the renderer uploads
// textures, read back as raw blocks, against the model's memory image. PCSX2 emulates GS memory
// faithfully; a console is the final word (D-69's hardware checks).
EMBER_TEST(GsSwizzle, MatchesTheGs)
{
    using namespace ember::gfx;

    gs::Device device;
    gs::DisplayMode mode;
    mode.standard = gs::Standard::Ntsc;
    EMBER_REQUIRE(device.init(mode));

    // The texture arena's first whole page.
    const u32 base = (device.layout().texture_begin_block + kGsPageBlocks - 1) / kGsPageBlocks * kGsPageBlocks;

    struct Case
    {
        GsPsm psm;
        u32 width;
        u32 height;
        u32 offset; // blocks past `base`: a base off the page boundary
    };
    constexpr Case kCases[] = {
        { GsPsm::T8, 128, 64, 0 },  { GsPsm::T8, 256, 64, 0 },  { GsPsm::T4, 128, 128, 0 },
        { GsPsm::Ct16, 64, 64, 0 }, { GsPsm::Ct32, 64, 32, 0 }, { GsPsm::T8, 128, 64, 3 },
    };

    for (const Case& c : kCases)
    {
        const u32 bw = c.width / 64;
        const u32 image_blocks = (c.width / gs_page_width(c.psm)) * (c.height / gs_page_height(c.psm)) * kGsPageBlocks;
        const u32 blocks = (c.offset + image_blocks + kGsPageBlocks - 1) / kGsPageBlocks * kGsPageBlocks;

        // The upload, from 16-byte aligned memory as the renderer's are.
        const usize texel_bytes = linear_bytes(c.psm, c.width, c.height);
        mem::UniquePtr<u8[]> texels = pattern(c.psm, c.width, c.height);
        const std::span<const Qword> pixels{ static_cast<const Qword*>(static_cast<const void*>(texels.get())),
                                             texel_bytes / sizeof(Qword) };
        device.upload_image(pixels, base + c.offset, bw, static_cast<gs::Psm>(c.psm), c.width, c.height);

        // The blocks back, as PSMCT32 rows of a 64-wide buffer: a block a row.
        const usize memory_bytes = static_cast<usize>(blocks) * kGsBlockBytes;
        mem::UniquePtr<Qword[]> readback =
            mem::make_unique<Qword[]>(mem::Tag::Tests, memory_bytes / sizeof(Qword), mem::Alignment::Align64);
        EMBER_REQUIRE(
            device.read_vram(base, 1, gs::Psm::Ct32, 0, 0, 64, blocks, { readback.get(), memory_bytes / 16 }));

        // Those rows are pixels, not blocks: written as a PSMCT32 image at block 0 they are the raw
        // blocks VRAM holds.
        mem::UniquePtr<u8[]> vram = mem::make_unique<u8[]>(mem::Tag::Tests, memory_bytes);
        const std::span<const u8> rows{ static_cast<const u8*>(static_cast<const void*>(readback.get())),
                                        memory_bytes };
        EMBER_REQUIRE(encode_level(rows, GsPsm::Ct32, 0, 1, 64, blocks, { vram.get(), memory_bytes }));

        // What the model says the GS stored.
        mem::UniquePtr<u8[]> model = mem::make_unique<u8[]>(mem::Tag::Tests, memory_bytes);
        std::memset(model.get(), 0, memory_bytes);
        EMBER_REQUIRE(encode_level({ texels.get(), texel_bytes }, c.psm, c.offset, bw, c.width, c.height,
                                   { model.get(), memory_bytes }));

        // The image's own blocks only: the ones before `offset` hold whatever VRAM had.
        const usize first = static_cast<usize>(c.offset) * kGsBlockBytes;
        const usize length = static_cast<usize>(image_blocks) * kGsBlockBytes;
        u32 wrong = 0;
        for (usize i = first; i < first + length; ++i)
        {
            wrong += vram[i] != model[i] ? 1u : 0u;
        }

        if (wrong != 0)
        {
            log::error(log::Channel::Test, "GsSwizzle: PSM %02x %ux%u at block +%u: %u of %u bytes differ",
                       static_cast<u32>(c.psm), c.width, c.height, c.offset, wrong, static_cast<u32>(length));
        }
        EMBER_CHECK_EQ(wrong, 0u);
    }

    device.shutdown();
}

#endif
