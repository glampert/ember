// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image_tests.cpp
// Brief: Captures' PNG encoding (engine/renderer/image.hpp) on both platforms: the chunk layout,
//        every chunk's CRC, the IDAT's zlib stream inflated back to the filtered rows, and
//        write_capture's file in user/captures; decode_png on every row filter, split image data
//        and corrupt files; compare_images and its diff picture; on PS2, the boot splash the engine bakes
//        (renderer/splash.hpp).
// ================================================================================================

#include "ember/engine/compression/compression.hpp"
#include "ember/engine/containers/array.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/splash.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2
    #include "splash/ember.splash.hpp"
#endif // EMBER_PLATFORM_PS2

#include <cstring>

using namespace ember;
using namespace ember::renderer;

namespace
{

u32 read_be(const u8* p)
{
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3];
}

// A picture of varied pixels: every filter predicts something different from them.
void fill_test_picture(Image& image)
{
    for (u32 i = 0; i < image.bytes(); ++i)
    {
        image.rgb[i] = static_cast<u8>((i * 37u) ^ (i >> 3) ^ (i * i >> 5));
    }
}

// A diagonal ramp of values 0 to 3, as gentle gradients are: Paeth's predictor ties there between
// above and upper-left (above = 3 * upper-left - 2 * left), which varied values almost never do,
// and a decoder that breaks the tie the wrong way still passes them. At 29 x 15 its Paeth rows
// hold 84 such ties.
void fill_low_range_picture(Image& image)
{
    const u32 row_bytes = image.width * 3;
    for (u32 i = 0; i < image.bytes(); ++i)
    {
        const u32 x = i % row_bytes;
        const u32 y = i / row_bytes;
        image.rgb[i] = static_cast<u8>((x * 2u + y * 3u) % 4u);
    }
}

u8 paeth(u8 a, u8 b, u8 c)
{
    const s32 p = static_cast<s32>(a) + b - c;
    const s32 pa = p > a ? p - a : a - p;
    const s32 pb = p > b ? p - b : b - p;
    const s32 pc = p > c ? p - c : c - p;
    return pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
}

void put_be(Array<u8>& out, u32 value)
{
    out.push_back(static_cast<u8>(value >> 24));
    out.push_back(static_cast<u8>(value >> 16));
    out.push_back(static_cast<u8>(value >> 8));
    out.push_back(static_cast<u8>(value));
}

void put_chunk(Array<u8>& out, const char* type, const u8* data, u32 length)
{
    put_be(out, length);
    const u32 start = out.size();
    for (u32 i = 0; i < 4; ++i)
    {
        out.push_back(static_cast<u8>(type[i]));
    }
    for (u32 i = 0; i < length; ++i)
    {
        out.push_back(data[i]);
    }
    put_be(out, compression::crc32(0, { out.data() + start, out.size() - start }));
}

struct PngOptions
{
    u32 idat_chunks = 1; // the zlib stream split over this many IDATs
    bool bad_adler = false;
};

// A PNG of `image` written as other tools write them: row y with filter y % 5, so every filter
// appears, rather than encode_png's filter 0 alone.
bool build_filtered_png(const Image& image, const PngOptions& options, Array<u8>& out)
{
    const u32 row_bytes = image.width * 3;
    const u32 raw_size = image.height * (row_bytes + 1);
    Array<u8> raw;
    Array<u8> packed;
    compression::Deflater deflater;
    if (!raw.init(raw_size, mem::Tag::Tests) ||
        !packed.init(compression::deflate_bound(raw_size) + 6, mem::Tag::Tests) || !deflater.init(mem::Tag::Tests) ||
        !out.init(packed.capacity() + 256, mem::Tag::Tests))
    {
        return false;
    }

    for (u32 y = 0; y < image.height; ++y)
    {
        const u8* const row = image.rgb.get() + y * row_bytes;
        const u8* const prior = y > 0 ? row - row_bytes : nullptr;
        const u8 filter = static_cast<u8>(y % 5);
        raw.push_back(filter);
        for (u32 x = 0; x < row_bytes; ++x)
        {
            const u8 left = x >= 3 ? row[x - 3] : 0;
            const u8 above = prior != nullptr ? prior[x] : 0;
            const u8 upper_left = prior != nullptr && x >= 3 ? prior[x - 3] : 0;
            const u8 predicted = filter == 0   ? 0
                                 : filter == 1 ? left
                                 : filter == 2 ? above
                                 : filter == 3 ? static_cast<u8>((left + above) >> 1)
                                               : paeth(left, above, upper_left);
            raw.push_back(static_cast<u8>(row[x] - predicted));
        }
    }

    // The zlib stream: header, raw deflate, Adler-32.
    packed.push_back(0x78);
    packed.push_back(0x01);
    u8* const body = packed.data() + packed.size();
    const s64 size = deflater.deflate({ raw.data(), raw.size() }, { body, packed.capacity() - packed.size() - 4 });
    if (size < 0)
    {
        return false;
    }
    for (s64 i = 0; i < size; ++i)
    {
        packed.push_back(body[i]);
    }
    const u32 adler = compression::adler32(compression::kAdler32Init, { raw.data(), raw.size() });
    put_be(packed, options.bad_adler ? adler ^ 1u : adler);

    constexpr u8 kSignature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    for (const u8 byte : kSignature)
    {
        out.push_back(byte);
    }
    u8 header[13] = { 0, 0, 0, 0, 0, 0, 0, 0, 8, 2, 0, 0, 0 };
    header[0] = static_cast<u8>(image.width >> 24);
    header[1] = static_cast<u8>(image.width >> 16);
    header[2] = static_cast<u8>(image.width >> 8);
    header[3] = static_cast<u8>(image.width);
    header[4] = static_cast<u8>(image.height >> 24);
    header[5] = static_cast<u8>(image.height >> 16);
    header[6] = static_cast<u8>(image.height >> 8);
    header[7] = static_cast<u8>(image.height);
    put_chunk(out, "IHDR", header, sizeof(header));

    // An ancillary chunk a reader must skip.
    const u8 text[] = { 'h', 'i' };
    put_chunk(out, "tEXt", text, sizeof(text));

    const u32 piece = (packed.size() + options.idat_chunks - 1) / options.idat_chunks;
    for (u32 at = 0; at < packed.size(); at += piece)
    {
        const u32 length = packed.size() - at < piece ? packed.size() - at : piece;
        put_chunk(out, "IDAT", packed.data() + at, length);
    }
    put_chunk(out, "IEND", nullptr, 0);
    return true;
}

bool same_pixels(const Image& a, const Image& b)
{
    return a.width == b.width && a.height == b.height && std::memcmp(a.rgb.get(), b.rgb.get(), a.bytes()) == 0;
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

EMBER_TEST(Image, DecodesWhatItEncodes)
{
    Image image;
    image.allocate(37, 23);
    EMBER_REQUIRE(image.valid());
    fill_test_picture(image);

    const usize bound = png_bound(image.width, image.height);
    mem::UniquePtr<u8[]> png{ static_cast<u8*>(mem::alloc(bound, mem::Tag::Tests)) };
    const usize size = encode_png(image, { png.get(), bound });
    EMBER_REQUIRE(size > 0);

    Image decoded;
    EMBER_REQUIRE(decode_png({ png.get(), size }, decoded));
    EMBER_CHECK(same_pixels(decoded, image));
}

EMBER_TEST(Image, DecodesEveryRowFilterAndSplitData)
{
    for (u32 picture = 0; picture < 2; ++picture)
    {
        Image image;
        image.allocate(29, 15); // 15 rows: each of the five filters three times
        EMBER_REQUIRE(image.valid());
        if (picture == 0)
        {
            fill_test_picture(image);
        }
        else
        {
            fill_low_range_picture(image);
        }

        for (u32 chunks : { 1u, 3u })
        {
            Array<u8> png;
            PngOptions options;
            options.idat_chunks = chunks;
            EMBER_REQUIRE(build_filtered_png(image, options, png));

            Image decoded;
            EMBER_REQUIRE(decode_png({ png.data(), png.size() }, decoded));
            EMBER_CHECK(same_pixels(decoded, image));
        }
    }
}

EMBER_TEST(Image, RefusesCorruptPngs)
{
    Image image;
    image.allocate(8, 5);
    EMBER_REQUIRE(image.valid());
    fill_test_picture(image);

    Image decoded;

    // A wrong Adler-32 (every chunk's CRC right).
    {
        Array<u8> png;
        PngOptions options;
        options.bad_adler = true;
        EMBER_REQUIRE(build_filtered_png(image, options, png));
        EMBER_CHECK(!decode_png({ png.data(), png.size() }, decoded));
        EMBER_CHECK(!decoded.valid());
    }

    Array<u8> png;
    EMBER_REQUIRE(build_filtered_png(image, {}, png));

    // A byte of IHDR's data changed: its CRC no longer matches.
    png[8 + 8 + 3] ^= 0x01;
    EMBER_CHECK(!decode_png({ png.data(), png.size() }, decoded));
    png[8 + 8 + 3] ^= 0x01;
    EMBER_CHECK(decode_png({ png.data(), png.size() }, decoded));

    // Cut short, or not a PNG.
    EMBER_CHECK(!decode_png({ png.data(), png.size() - 12 }, decoded));
    png[1] = 'Q';
    EMBER_CHECK(!decode_png({ png.data(), png.size() }, decoded));
}

EMBER_TEST(Image, ComparesWithATolerance)
{
    Image a;
    Image b;
    a.allocate(4, 3);
    b.allocate(4, 3);
    EMBER_REQUIRE(a.valid() && b.valid());
    fill_test_picture(a);
    std::memcpy(b.rgb.get(), a.rgb.get(), a.bytes());

    ImageDiff diff = compare_images(a, b, 0);
    EMBER_CHECK(diff.same_size);
    EMBER_CHECK_EQ(diff.max_error, 0);
    EMBER_CHECK_EQ(diff.over, 0u);

    // Pixel (1, 2) off by exactly the tolerance in green, pixel (3, 2) by one more in blue.
    auto shift = [](Image& image, u32 x, u32 y, u32 channel, u8 by)
    {
        u8& value = image.rgb[(y * image.width + x) * 3 + channel];
        value = value >= 128 ? static_cast<u8>(value - by) : static_cast<u8>(value + by);
    };
    shift(b, 1, 2, 1, 4);
    shift(b, 3, 2, 2, 5);

    diff = compare_images(a, b, 4);
    EMBER_CHECK_EQ(diff.max_error, 5);
    EMBER_CHECK_EQ(diff.over, 1u);
    EMBER_CHECK_EQ(diff.first_x, 3u);
    EMBER_CHECK_EQ(diff.first_y, 2u);

    diff = compare_images(a, b, 3);
    EMBER_CHECK_EQ(diff.over, 2u);
    EMBER_CHECK_EQ(diff.first_x, 1u);

    // The diff picture: over in red, the rest the reference dimmed.
    Image picture;
    EMBER_REQUIRE(make_diff_image(a, b, 4, picture));
    const u8* const red = picture.rgb.get() + (2 * 4 + 3) * 3;
    EMBER_CHECK(red[0] == 255 && red[1] == 0 && red[2] == 0);
    EMBER_CHECK_EQ(picture.rgb[0], static_cast<u8>(b.rgb[0] / 3));

    Image other;
    other.allocate(4, 4);
    EMBER_REQUIRE(other.valid());
    EMBER_CHECK(!compare_images(a, other, 255).same_size);
    EMBER_CHECK(!make_diff_image(a, other, 0, picture));
}
