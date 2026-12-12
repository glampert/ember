// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image_tests.cpp
// Brief: Captures' PNG encoding (engine/renderer/image.hpp) on both platforms: the chunk layout,
//        every chunk's CRC, the IDAT's zlib stream inflated back to the filtered rows, and
//        write_capture's file in user/captures; on PS2, the boot splash the engine bakes
//        (renderer/splash.hpp).
// ================================================================================================

#include "ember/engine/compression/compression.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/splash.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2
    #include "splash/ember.splash.hpp"
#endif // EMBER_PLATFORM_PS2

#include <cstring>

using namespace ember;

namespace
{

u32 read_be(const u8* p)
{
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3];
}

} // namespace

EMBER_TEST(Image, EncodesAPng)
{
    renderer::Image image;
    image.allocate(3, 2);
    EMBER_REQUIRE(image.valid());
    for (u32 i = 0; i < 18; ++i)
    {
        image.rgb[i] = static_cast<u8>(i * 13);
    }

    const usize bound = renderer::png_bound(3, 2);
    mem::UniquePtr<u8[]> out = mem::make_unique<u8[]>(mem::Tag::Debug, bound);
    const usize size = renderer::encode_png(image, { out.get(), bound });
    EMBER_REQUIRE(size > 8 + 25 + 12 + 12);
    const u8* const png = out.get();

    const u8 signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    EMBER_CHECK(std::memcmp(png, signature, 8) == 0);

    // IHDR: 13 bytes, 3 x 2, 8-bit RGB.
    EMBER_CHECK_EQ(read_be(png + 8), 13u);
    EMBER_CHECK(std::memcmp(png + 12, "IHDR", 4) == 0);
    EMBER_CHECK_EQ(read_be(png + 16), 3u);
    EMBER_CHECK_EQ(read_be(png + 20), 2u);
    EMBER_CHECK(png[24] == 8 && png[25] == 2 && png[26] == 0 && png[27] == 0 && png[28] == 0);

    // Every chunk's CRC covers its type and data; IDAT holds a zlib stream of the filtered rows.
    usize pos = 8;
    bool idat_checked = false;
    bool ended = false;
    while (pos + 12 <= size)
    {
        const u32 length = read_be(png + pos);
        const u8* const type = png + pos + 4;
        const u32 crc = read_be(png + pos + 8 + length);
        EMBER_CHECK_EQ(compression::crc32(0, { type, 4u + length }), crc);

        if (std::memcmp(type, "IDAT", 4) == 0)
        {
            const u8* const data = type + 4;
            EMBER_CHECK(data[0] == 0x78 && ((data[0] << 8) | data[1]) % 31 == 0);

            u8 rows[2 * (1 + 9)] = {};
            compression::Inflater inflater;
            EMBER_REQUIRE(inflater.init(mem::Tag::Debug));
            EMBER_CHECK(inflater.inflate({ data + 2, length - 6u }, rows));
            for (u32 y = 0; y < 2; ++y)
            {
                EMBER_CHECK_EQ(rows[y * 10], u8{ 0 }); // filter: none
                EMBER_CHECK(std::memcmp(rows + y * 10 + 1, image.rgb.get() + y * 9, 9) == 0);
            }

            // Adler-32 of the rows, big-endian, closes the stream: a = 1 + sum, b = sum of the a's.
            u32 a = 1;
            u32 b = 0;
            for (u8 byte : rows)
            {
                a = (a + byte) % 65521;
                b = (b + a) % 65521;
            }
            EMBER_CHECK_EQ(read_be(data + length - 4), (b << 16) | a);
            idat_checked = true;
        }

        ended = std::memcmp(type, "IEND", 4) == 0;
        pos += 12 + length;
    }
    EMBER_CHECK(idat_checked);
    EMBER_CHECK(ended && pos == size);

    // Too small a buffer writes nothing.
    EMBER_CHECK_EQ(renderer::encode_png(image, { out.get(), 16 }), usize{ 0 });
}

EMBER_TEST(Image, AllocateAndReset)
{
    renderer::Image image;
    EMBER_CHECK(!image.valid());
    image.allocate(4, 4);
    EMBER_CHECK(image.valid() && image.bytes() == 48 && image.pixels().size() == 48);
    image.reset();
    EMBER_CHECK(!image.valid() && image.width == 0);
}

EMBER_TEST(Image, CapturesGoInTheirFolder)
{
    namespace fs = sys::fs;

    // The folder may hold an earlier run's captures: remove it afterwards only if this made it.
    fs::ResolvedPath folder;
    EMBER_REQUIRE(fs::resolve(renderer::kCaptureDirectory, folder));
    const bool existed = fs::directory_exists(folder);

    renderer::Image image;
    image.allocate(8, 2);
    EMBER_REQUIRE(image.valid());
    std::memset(image.pixels().data(), 0x40, image.bytes());
    EMBER_CHECK(renderer::write_capture(image, "image-tests"));

    const char* path = "user/captures/image-tests.png";
    fs::ReadFile reader;
    EMBER_REQUIRE(reader.open(path));
    u8 signature[8] = {};
    EMBER_CHECK_EQ(reader.read(signature, sizeof(signature)), sizeof(signature));
    reader.close();
    EMBER_CHECK(signature[0] == 0x89 && signature[1] == 'P' && signature[2] == 'N' && signature[3] == 'G');

    EMBER_CHECK(fs::remove(path));
    if (!existed)
    {
        EMBER_CHECK(fs::remove_directory(renderer::kCaptureDirectory));
    }
}

#if EMBER_PLATFORM_PS2

EMBER_TEST(Splash, EngineLogoIsBaked)
{
    const renderer::SplashImage& splash = splash::kEmber;

    // DMA sources: 64-byte aligned.
    EMBER_CHECK_EQ(reinterpret_cast<usize>(splash.indices) & 63u, usize{ 0 });
    EMBER_CHECK_EQ(reinterpret_cast<usize>(splash.palette) & 63u, usize{ 0 });

    // Opaque in the GS's scale (0x80) everywhere, over a black background.
    for (u32 i = 0; i < 256; ++i)
    {
        EMBER_CHECK_EQ(splash.palette[i] >> 24, 0x80u);
    }
    EMBER_CHECK(splash.background.r == 0 && splash.background.g == 0 && splash.background.b == 0);

    // The corners are background (the logo is fitted inside the box), and the picture is not empty.
    u32 lit = 0;
    for (u32 i = 0; i < renderer::kSplashWidth * renderer::kSplashHeight; ++i)
    {
        const u32 colour = splash.palette[splash.indices[i]] & 0xFFFFFFu;
        lit += colour != 0 ? 1u : 0u;
    }
    EMBER_CHECK(lit > 1000);
    EMBER_CHECK_EQ(splash.palette[splash.indices[0]] & 0xFFFFFFu, 0u);
}

#endif // EMBER_PLATFORM_PS2
