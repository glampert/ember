// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: compression_tests.cpp
// Brief: engine/compression/: zlib's CRC-32 vectors, deflate/inflate round trips on compressible
//        and random data, the bound, output that does not fit, and damaged or short streams.
// ================================================================================================

#include "ember/engine/compression/compression.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>
#include <string_view>

using namespace ember;

namespace
{

constexpr u32 kBytes = 96 * 1024; // past one 32 KiB inflate window and one 31 KiB stored block

std::span<const u8> bytes_of(std::string_view text)
{
    return { reinterpret_cast<const u8*>(text.data()), text.size() };
}

u32 next_random(u32& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// Text-like data: repeats, so it deflates well.
void fill_compressible(std::span<u8> out)
{
    constexpr std::string_view kWords = "the quick brown fox jumps over the lazy memory card ";
    u32 state = 7;
    for (usize i = 0; i < out.size(); ++i)
    {
        out[i] = static_cast<u8>(kWords[(i + (next_random(state) & 3u)) % kWords.size()]);
    }
}

void fill_random(std::span<u8> out, u32 seed)
{
    u32 state = seed;
    for (u8& byte : out)
    {
        byte = static_cast<u8>(next_random(state) >> 24);
    }
}

mem::UniquePtr<u8[]> buffer(u32 bytes)
{
    return mem::make_unique<u8[]>(mem::Tag::Tests, bytes, mem::Alignment::Align16);
}

} // namespace

EMBER_TEST(Compression, Crc32MatchesZlib)
{
    EMBER_CHECK_EQ(compression::crc32(0, {}), 0u);
    EMBER_CHECK_EQ(compression::crc32(0, bytes_of("123456789")), 0xCBF43926u);
    EMBER_CHECK_EQ(compression::crc32(0, bytes_of("The quick brown fox jumps over the lazy dog")), 0x414FA339u);

    // In pieces: the previous value continues the checksum.
    const u32 first = compression::crc32(0, bytes_of("12345"));
    EMBER_CHECK_EQ(compression::crc32(first, bytes_of("6789")), 0xCBF43926u);
}

EMBER_TEST(Compression, Adler32MatchesZlib)
{
    EMBER_CHECK_EQ(compression::adler32(compression::kAdler32Init, {}), 1u);
    EMBER_CHECK_EQ(compression::adler32(compression::kAdler32Init, bytes_of("Wikipedia")), 0x11E60398u);
    EMBER_CHECK_EQ(compression::adler32(compression::kAdler32Init, bytes_of("123456789")), 0x091E01DEu);

    // In pieces: the previous value continues the checksum.
    const u32 first = compression::adler32(compression::kAdler32Init, bytes_of("12345"));
    EMBER_CHECK_EQ(compression::adler32(first, bytes_of("6789")), 0x091E01DEu);

    // Long runs of 0xFF: the sums are reduced before they can overflow 32 bits (zlib's NMAX).
    constexpr u32 kLong = 100000;
    auto ones = buffer(kLong);
    std::memset(ones.get(), 0xFF, kLong);
    EMBER_CHECK_EQ(compression::adler32(compression::kAdler32Init, { ones.get(), kLong }), 0x149A302Cu);
}

EMBER_TEST(Compression, RoundTripsCompressibleData)
{
    auto raw = buffer(kBytes);
    auto packed = buffer(compression::deflate_bound(kBytes));
    auto back = buffer(kBytes);
    fill_compressible({ raw.get(), kBytes });

    compression::Deflater deflater;
    EMBER_REQUIRE(deflater.init(mem::Tag::Tests));
    const s64 packed_bytes =
        deflater.deflate({ raw.get(), kBytes }, { packed.get(), compression::deflate_bound(kBytes) });
    EMBER_REQUIRE(packed_bytes > 0);
    EMBER_CHECK(packed_bytes < static_cast<s64>(kBytes / 2));

    compression::Inflater inflater;
    EMBER_REQUIRE(inflater.init(mem::Tag::Tests));
    std::memset(back.get(), 0xCD, kBytes);
    EMBER_CHECK(inflater.inflate({ packed.get(), static_cast<usize>(packed_bytes) }, { back.get(), kBytes }));
    EMBER_CHECK(std::memcmp(raw.get(), back.get(), kBytes) == 0);

    // The same compressor again: init per stream, not per object.
    const s64 again = deflater.deflate({ raw.get(), kBytes }, { packed.get(), compression::deflate_bound(kBytes) });
    EMBER_CHECK_EQ(again, packed_bytes);
}

EMBER_TEST(Compression, RandomDataFitsTheBound)
{
    auto raw = buffer(kBytes);
    const u32 bound = compression::deflate_bound(kBytes);
    auto packed = buffer(bound);
    auto back = buffer(kBytes);
    fill_random({ raw.get(), kBytes }, 99);

    compression::Deflater deflater;
    EMBER_REQUIRE(deflater.init(mem::Tag::Tests, 9));
    const s64 packed_bytes = deflater.deflate({ raw.get(), kBytes }, { packed.get(), bound });
    EMBER_REQUIRE(packed_bytes > 0);
    EMBER_CHECK(packed_bytes <= static_cast<s64>(bound));
    EMBER_CHECK(packed_bytes >= static_cast<s64>(kBytes)); // random bytes do not shrink

    // An output no bigger than the input refuses incompressible data (callers then store it).
    EMBER_CHECK_EQ(deflater.deflate({ raw.get(), kBytes }, { packed.get(), kBytes }), -1);

    const s64 refilled = deflater.deflate({ raw.get(), kBytes }, { packed.get(), bound });
    compression::Inflater inflater;
    EMBER_REQUIRE(inflater.init(mem::Tag::Tests));
    EMBER_CHECK(inflater.inflate({ packed.get(), static_cast<usize>(refilled) }, { back.get(), kBytes }));
    EMBER_CHECK(std::memcmp(raw.get(), back.get(), kBytes) == 0);
}

EMBER_TEST(Compression, EmptyInput)
{
    u8 packed[64] = {};
    compression::Deflater deflater;
    EMBER_REQUIRE(deflater.init(mem::Tag::Tests));
    const s64 packed_bytes = deflater.deflate({}, packed);
    EMBER_REQUIRE(packed_bytes > 0);

    compression::Inflater inflater;
    EMBER_REQUIRE(inflater.init(mem::Tag::Tests));
    EMBER_CHECK(inflater.inflate({ packed, static_cast<usize>(packed_bytes) }, {}));
}

EMBER_TEST(Compression, StreamsInPieces)
{
    auto raw = buffer(kBytes);
    auto packed = buffer(compression::deflate_bound(kBytes));
    auto back = buffer(kBytes);
    fill_compressible({ raw.get(), kBytes });

    compression::Deflater deflater;
    EMBER_REQUIRE(deflater.init(mem::Tag::Tests));
    const s64 packed_bytes =
        deflater.deflate({ raw.get(), kBytes }, { packed.get(), compression::deflate_bound(kBytes) });
    EMBER_REQUIRE(packed_bytes > 0);

    // Pieces of every awkward size, as a file read through a small staging buffer gives them.
    compression::Inflater inflater;
    EMBER_REQUIRE(inflater.init(mem::Tag::Tests));
    for (const u32 piece : { 1u, 7u, 512u, 4096u })
    {
        std::memset(back.get(), 0, kBytes);
        inflater.begin({ back.get(), kBytes });

        compression::InflateStatus status = compression::InflateStatus::NeedsInput;
        for (u32 offset = 0; offset < static_cast<u32>(packed_bytes); offset += piece)
        {
            const u32 left = static_cast<u32>(packed_bytes) - offset;
            const u32 count = left < piece ? left : piece;
            status = inflater.feed({ packed.get() + offset, count }, offset + count == static_cast<u32>(packed_bytes));
            if (status != compression::InflateStatus::NeedsInput)
            {
                break;
            }
        }

        EMBER_CHECK(status == compression::InflateStatus::Done);
        EMBER_CHECK_EQ(inflater.produced(), kBytes);
        EMBER_CHECK(std::memcmp(raw.get(), back.get(), kBytes) == 0);
    }
}

EMBER_TEST(Compression, DamagedStreamsFail)
{
    auto raw = buffer(kBytes);
    auto packed = buffer(compression::deflate_bound(kBytes));
    auto back = buffer(kBytes);
    fill_compressible({ raw.get(), kBytes });

    compression::Deflater deflater;
    EMBER_REQUIRE(deflater.init(mem::Tag::Tests));
    const s64 packed_bytes =
        deflater.deflate({ raw.get(), kBytes }, { packed.get(), compression::deflate_bound(kBytes) });
    EMBER_REQUIRE(packed_bytes > 16);
    const usize size = static_cast<usize>(packed_bytes);

    compression::Inflater inflater;
    EMBER_REQUIRE(inflater.init(mem::Tag::Tests));

    // Cut short, and with a missing last byte.
    EMBER_CHECK(!inflater.inflate({ packed.get(), size / 2 }, { back.get(), kBytes }));
    EMBER_CHECK(!inflater.inflate({ packed.get(), size - 1 }, { back.get(), kBytes }));

    // An output of the wrong size: too small, too big.
    EMBER_CHECK(!inflater.inflate({ packed.get(), size }, { back.get(), kBytes - 1 }));
    auto bigger = buffer(kBytes + 1);
    EMBER_CHECK(!inflater.inflate({ packed.get(), size }, { bigger.get(), kBytes + 1 }));

    // Garbage: every result is a clean failure (ASan watches the buffers).
    u32 state = 5;
    for (u32 trial = 0; trial < 64; ++trial)
    {
        fill_random({ packed.get(), size }, state + trial);
        EMBER_CHECK(!inflater.inflate({ packed.get(), size }, { back.get(), kBytes }));
        next_random(state);
    }

    // A flipped bit in a good stream.
    const s64 again = deflater.deflate({ raw.get(), kBytes }, { packed.get(), compression::deflate_bound(kBytes) });
    EMBER_REQUIRE(again == packed_bytes);
    packed.get()[size / 3] ^= 0x10;
    const bool inflated = inflater.inflate({ packed.get(), size }, { back.get(), kBytes });
    EMBER_CHECK(!inflated || std::memcmp(raw.get(), back.get(), kBytes) != 0);
}

EMBER_TEST(Compression, Bound)
{
    EMBER_CHECK(compression::deflate_bound(0) >= 5u);
    EMBER_CHECK(compression::deflate_bound(kBytes) > kBytes);
    EMBER_CHECK_EQ(compression::deflate_bound(0xFFFFFFFFu), 0xFFFFFFFFu);
}
