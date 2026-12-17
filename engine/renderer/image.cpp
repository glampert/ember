// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image.cpp
// Brief: Captured frames, their PNG writer and reader, and comparisons. See image.hpp.
//
// The PNG is the smallest valid one: 8-bit RGB (colour type 2), every row filter 0 (none), one
// IDAT holding a zlib stream (a 2-byte header, the raw deflate compression::Deflater writes, the
// rows' compression::adler32), chunk CRCs from compression::crc32. Flat test pictures deflate to a
// few kilobytes, which matters when a console writes them over USB.
//
// The reader takes the same format from any writer: all five row filters (other tools pick them
// per row) and the stream split over several IDAT chunks, gathered into one buffer and inflated
// at once (compression::Inflater, raw deflate between zlib's header and Adler-32).
// ================================================================================================

#include "ember/engine/renderer/image.hpp"

#include "ember/engine/compression/compression.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/fs.hpp"

#include <cstdio>
#include <cstring>

namespace ember::renderer
{
namespace
{

constexpr u8 kSignature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
constexpr u32 kChunkOverhead = 12; // length, type, CRC

// zlib's header for deflate with a 32 KiB window and no dictionary: (0x78 << 8 | 0x01) % 31 == 0.
constexpr u8 kZlibHeader[2] = { 0x78, 0x01 };

class Writer
{
public:
    explicit Writer(std::span<u8> out)
        : m_out{ out }
    {
    }

    bool fits(usize bytes) const { return m_used + bytes <= m_out.size(); }

    void bytes(std::span<const u8> data)
    {
        std::memcpy(m_out.data() + m_used, data.data(), data.size());
        m_used += data.size();
    }

    void u32_be(u32 value)
    {
        const u8 data[4] = { static_cast<u8>(value >> 24), static_cast<u8>(value >> 16), static_cast<u8>(value >> 8),
                             static_cast<u8>(value) };
        bytes(data);
    }

    // A chunk's length and type; its data follows, then end_chunk.
    void begin_chunk(const char (&type)[5], u32 length)
    {
        u32_be(length);
        m_chunk_start = m_used;
        bytes({ static_cast<const u8*>(static_cast<const void*>(type)), 4 });
    }

    void end_chunk()
    {
        const std::span<const u8> covered{ m_out.data() + m_chunk_start, m_used - m_chunk_start };
        u32_be(compression::crc32(0, covered));
    }

    u8* cursor() { return m_out.data() + m_used; }
    void advance(usize bytes) { m_used += bytes; }
    usize used() const { return m_used; }
    usize remaining() const { return m_out.size() - m_used; }

private:
    std::span<u8> m_out;
    usize m_used = 0;
    usize m_chunk_start = 0;
};

usize raw_bytes(u32 width, u32 height)
{
    return static_cast<usize>(height) * (1u + static_cast<usize>(width) * 3u);
}

// The largest picture decode_png takes: references are frame captures.
constexpr u32 kMaxDecodeSide = 4096;

// The largest PNG file read_png reads.
constexpr u64 kMaxPngFile = 32u * 1024u * 1024u;

u32 read_u32_be(const u8* bytes)
{
    return static_cast<u32>(bytes[0]) << 24 | static_cast<u32>(bytes[1]) << 16 | static_cast<u32>(bytes[2]) << 8 |
           static_cast<u32>(bytes[3]);
}

bool is_type(const u8* type, const char (&name)[5])
{
    return std::memcmp(type, name, 4) == 0;
}

EMBER_COLD_FN bool refuse(const char* why)
{
    log::error(log::Channel::Renderer, "PNG not decoded: %s", why);
    return false;
}

// PNG's Paeth predictor: whichever of left, above and upper-left is nearest left + above - upper-left.
u8 paeth(u8 a, u8 b, u8 c)
{
    const s32 p = static_cast<s32>(a) + static_cast<s32>(b) - static_cast<s32>(c);
    const s32 pa = p > a ? p - a : a - p;
    const s32 pb = p > b ? p - b : b - p;
    const s32 pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc)
    {
        return a;
    }
    return pb <= pc ? b : c;
}

// Undoes the row filters of `raw` (each row a filter byte and width * 3 bytes) into `out`.
bool unfilter(const u8* raw, Image& out)
{
    constexpr usize kBytesPerPixel = 3;
    const usize row_bytes = static_cast<usize>(out.width) * kBytesPerPixel;

    for (u32 y = 0; y < out.height; ++y)
    {
        const u8* const source = raw + y * (row_bytes + 1);
        const u8 filter = source[0];
        const u8* const row = source + 1;
        u8* const dst = out.rgb.get() + y * row_bytes;
        const u8* const prior = y > 0 ? dst - row_bytes : nullptr;

        for (usize x = 0; x < row_bytes; ++x)
        {
            const u8 left = x >= kBytesPerPixel ? dst[x - kBytesPerPixel] : 0;
            const u8 above = prior != nullptr ? prior[x] : 0;
            const u8 upper_left = prior != nullptr && x >= kBytesPerPixel ? prior[x - kBytesPerPixel] : 0;

            u32 predicted = 0;
            switch (filter)
            {
            case 0: predicted = 0; break;
            case 1: predicted = left; break;
            case 2: predicted = above; break;
            case 3: predicted = (static_cast<u32>(left) + above) >> 1; break;
            case 4: predicted = paeth(left, above, upper_left); break;
            default: return refuse("an unknown row filter");
            }
            dst[x] = static_cast<u8>(row[x] + predicted);
        }
    }
    return true;
}

} // namespace

void Image::allocate(u32 new_width, u32 new_height)
{
    reset();
    const usize size = static_cast<usize>(new_width) * new_height * 3;
    rgb.reset(static_cast<u8*>(mem::try_alloc(size, mem::Tag::Debug, mem::Alignment::Align64)));
    if (rgb != nullptr)
    {
        width = new_width;
        height = new_height;
    }
    else
    {
        log::error(log::Channel::Renderer, "No memory for a %ux%u capture (%zu bytes)", new_width, new_height, size);
    }
}

void Image::reset()
{
    rgb.reset();
    width = 0;
    height = 0;
}

usize png_bound(u32 width, u32 height)
{
    const usize raw = raw_bytes(width, height);
    return sizeof(kSignature) + (kChunkOverhead + 13) + kChunkOverhead + sizeof(kZlibHeader) +
           compression::deflate_bound(static_cast<u32>(raw)) + 4 + kChunkOverhead;
}

usize encode_png(const Image& image, std::span<u8> out)
{
    EMBER_ASSERT(image.valid());
    if (out.size() < png_bound(image.width, image.height))
    {
        return 0;
    }

    // The rows with their filter bytes (0: none).
    const usize raw_size = raw_bytes(image.width, image.height);
    mem::UniquePtr<u8[]> raw{ static_cast<u8*>(mem::try_alloc(raw_size, mem::Tag::Debug)) };
    compression::Deflater deflater;
    if (raw == nullptr || !deflater.init(mem::Tag::Debug, 1))
    {
        log::error(log::Channel::Renderer, "No memory to encode a %ux%u PNG", image.width, image.height);
        return 0;
    }

    const usize row_bytes = static_cast<usize>(image.width) * 3;
    for (u32 y = 0; y < image.height; ++y)
    {
        u8* const row = raw.get() + y * (row_bytes + 1);
        row[0] = 0;
        std::memcpy(row + 1, image.rgb.get() + y * row_bytes, row_bytes);
    }

    const std::span<const u8> rows{ raw.get(), raw_size };

    Writer writer{ out };
    writer.bytes(kSignature);

    writer.begin_chunk("IHDR", 13);
    writer.u32_be(image.width);
    writer.u32_be(image.height);
    const u8 format[5] = { 8, 2, 0, 0, 0 }; // 8 bits, RGB, deflate, adaptive filters, no interlace
    writer.bytes(format);
    writer.end_chunk();

    // IDAT's length is known once the rows are deflated: write it after.
    const usize length_at = writer.used();
    writer.begin_chunk("IDAT", 0);
    writer.bytes(kZlibHeader);
    const s64 packed = deflater.deflate(rows, { writer.cursor(), writer.remaining() });
    if (packed < 0)
    {
        return 0;
    }
    writer.advance(static_cast<usize>(packed));
    writer.u32_be(compression::adler32(compression::kAdler32Init, rows));

    const u32 idat_length = static_cast<u32>(writer.used() - length_at - 8);
    out[length_at + 0] = static_cast<u8>(idat_length >> 24);
    out[length_at + 1] = static_cast<u8>(idat_length >> 16);
    out[length_at + 2] = static_cast<u8>(idat_length >> 8);
    out[length_at + 3] = static_cast<u8>(idat_length);
    writer.end_chunk();

    writer.begin_chunk("IEND", 0);
    writer.end_chunk();
    return writer.used();
}

bool write_png(const Image& image, const char* path)
{
    if (!image.valid())
    {
        log::error(log::Channel::Renderer, "No capture to write to %s", path);
        return false;
    }

    const usize bound = png_bound(image.width, image.height);
    mem::UniquePtr<u8[]> out{ static_cast<u8*>(mem::try_alloc(bound, mem::Tag::Debug)) };
    if (out == nullptr)
    {
        log::error(log::Channel::Renderer, "No memory to encode %s (%zu bytes)", path, bound);
        return false;
    }

    const usize size = encode_png(image, { out.get(), bound });
    if (size == 0)
    {
        return false;
    }

    sys::fs::WriteFile file;
    const bool written = file.open(path, sys::fs::WriteMode::Truncate) &&
                         file.write(out.get(), static_cast<u32>(size)) == size && file.close();
    if (!written)
    {
        log::error(log::Channel::Renderer, "Could not write %s", path);
        return false;
    }

    log::info(log::Channel::Renderer, "Capture %ux%u written to %s (%zu bytes)", image.width, image.height, path, size);
    return true;
}

bool decode_png(std::span<const u8> png, Image& out)
{
    out.reset();
    if (png.size() < sizeof(kSignature) || std::memcmp(png.data(), kSignature, sizeof(kSignature)) != 0)
    {
        return refuse("no PNG signature");
    }

    // Walk the chunks: check each CRC, read the header and count the image data.
    u32 width = 0;
    u32 height = 0;
    bool have_header = false;
    bool ended = false;
    usize stream_size = 0;

    usize at = sizeof(kSignature);
    while (!ended && png.size() - at >= kChunkOverhead)
    {
        const u32 length = read_u32_be(png.data() + at);
        if (length > png.size() - at - kChunkOverhead)
        {
            return refuse("a chunk runs past the end");
        }

        const u8* const type = png.data() + at + 4;
        const u8* const data = type + 4;
        if (compression::crc32(0, { type, static_cast<usize>(length) + 4 }) != read_u32_be(data + length))
        {
            return refuse("a chunk's CRC is wrong");
        }

        if (is_type(type, "IHDR"))
        {
            if (have_header || length != 13)
            {
                return refuse("a bad IHDR");
            }
            width = read_u32_be(data);
            height = read_u32_be(data + 4);
            if (data[8] != 8 || data[9] != 2 || data[10] != 0 || data[11] != 0 || data[12] != 0)
            {
                return refuse("not 8-bit RGB without interlacing");
            }
            if (width == 0 || height == 0 || width > kMaxDecodeSide || height > kMaxDecodeSide)
            {
                return refuse("an empty or too large picture");
            }
            have_header = true;
        }
        else if (is_type(type, "IDAT"))
        {
            if (!have_header)
            {
                return refuse("image data before IHDR");
            }
            stream_size += length;
        }
        else if (is_type(type, "IEND"))
        {
            ended = true;
        }
        else if ((type[0] & 0x20) == 0)
        {
            return refuse("an unknown critical chunk"); // lowercase first letter: safe to skip
        }
        at += kChunkOverhead + length;
    }
    if (!have_header || !ended || stream_size < sizeof(kZlibHeader) + 4)
    {
        return refuse("no IHDR, IDAT or IEND");
    }

    // Gather the zlib stream from every IDAT.
    mem::UniquePtr<u8[]> stream{ static_cast<u8*>(mem::try_alloc(stream_size, mem::Tag::Debug)) };
    const usize raw_size = raw_bytes(width, height);
    mem::UniquePtr<u8[]> raw{ static_cast<u8*>(mem::try_alloc(raw_size, mem::Tag::Debug)) };
    if (stream == nullptr || raw == nullptr)
    {
        return refuse("no memory");
    }

    usize gathered = 0;
    for (at = sizeof(kSignature); gathered < stream_size;)
    {
        const u32 length = read_u32_be(png.data() + at);
        const u8* const type = png.data() + at + 4;
        if (is_type(type, "IDAT"))
        {
            std::memcpy(stream.get() + gathered, type + 4, length);
            gathered += length;
        }
        at += kChunkOverhead + length;
    }

    // zlib's header: deflate (method 8), no preset dictionary, its check bits right.
    const u8 cmf = stream[0];
    const u8 flg = stream[1];
    if ((cmf & 0x0F) != 8 || (flg & 0x20) != 0 || (static_cast<u32>(cmf) << 8 | flg) % 31 != 0)
    {
        return refuse("not a zlib deflate stream");
    }

    compression::Inflater inflater;
    if (!inflater.init(mem::Tag::Debug))
    {
        return refuse("no memory");
    }
    const std::span<const u8> packed{ stream.get() + sizeof(kZlibHeader), stream_size - sizeof(kZlibHeader) - 4 };
    if (!inflater.inflate(packed, { raw.get(), raw_size }))
    {
        return refuse("the image data does not inflate to the picture's size");
    }
    if (compression::adler32(compression::kAdler32Init, { raw.get(), raw_size }) !=
        read_u32_be(stream.get() + stream_size - 4))
    {
        return refuse("the image data's Adler-32 is wrong");
    }

    out.allocate(width, height);
    if (!out.valid())
    {
        return refuse("no memory");
    }
    if (!unfilter(raw.get(), out))
    {
        out.reset();
        return false;
    }
    return true;
}

bool read_png(const char* path, Image& out)
{
    out.reset();
    sys::fs::ReadFile file;
    if (!file.open(path))
    {
        log::error(log::Channel::Renderer, "Could not open %s", path);
        return false;
    }
    if (file.size() == 0 || file.size() > kMaxPngFile)
    {
        log::error(log::Channel::Renderer, "%s is empty or too large (%llu bytes)", path, file.size());
        return false;
    }

    const u32 size = static_cast<u32>(file.size());
    mem::UniquePtr<u8[]> bytes{ static_cast<u8*>(mem::try_alloc(size, mem::Tag::Debug)) };
    if (bytes == nullptr)
    {
        log::error(log::Channel::Renderer, "No memory to read %s (%u bytes)", path, size);
        return false;
    }
    if (file.read(bytes.get(), size) != size)
    {
        log::error(log::Channel::Renderer, "Could not read %s", path);
        return false;
    }

    if (!decode_png({ bytes.get(), size }, out))
    {
        log::error(log::Channel::Renderer, "Could not decode %s", path);
        return false;
    }
    return true;
}

ImageDiff compare_images(const Image& got, const Image& want, u8 tolerance)
{
    ImageDiff diff;
    if (!got.valid() || !want.valid() || got.width != want.width || got.height != want.height)
    {
        return diff;
    }
    diff.same_size = true;

    const u8* const a = got.rgb.get();
    const u8* const b = want.rgb.get();
    const usize pixels = static_cast<usize>(got.width) * got.height;
    for (usize i = 0; i < pixels; ++i)
    {
        u8 worst = 0;
        for (usize c = 0; c < 3; ++c)
        {
            const u8 x = a[i * 3 + c];
            const u8 y = b[i * 3 + c];
            const u8 error = static_cast<u8>(x > y ? x - y : y - x);
            worst = error > worst ? error : worst;
        }

        diff.max_error = worst > diff.max_error ? worst : diff.max_error;
        if (worst > tolerance)
        {
            if (diff.over == 0)
            {
                diff.first_x = static_cast<u32>(i % got.width);
                diff.first_y = static_cast<u32>(i / got.width);
            }
            ++diff.over;
        }
    }
    return diff;
}

bool make_diff_image(const Image& got, const Image& want, u8 tolerance, Image& out)
{
    out.reset();
    if (!got.valid() || !want.valid() || got.width != want.width || got.height != want.height)
    {
        return false;
    }
    out.allocate(want.width, want.height);
    if (!out.valid())
    {
        return false;
    }

    const usize pixels = static_cast<usize>(want.width) * want.height;
    for (usize i = 0; i < pixels; ++i)
    {
        const u8* const a = got.rgb.get() + i * 3;
        const u8* const b = want.rgb.get() + i * 3;
        u8* const d = out.rgb.get() + i * 3;

        bool over = false;
        for (usize c = 0; c < 3; ++c)
        {
            over = over || (a[c] > b[c] ? a[c] - b[c] : b[c] - a[c]) > tolerance;
        }

        if (over)
        {
            d[0] = 255;
            d[1] = 0;
            d[2] = 0;
        }
        else
        {
            d[0] = static_cast<u8>(b[0] / 3);
            d[1] = static_cast<u8>(b[1] / 3);
            d[2] = static_cast<u8>(b[2] / 3);
        }
    }
    return true;
}

bool write_capture(const Image& image, const char* name)
{
    // The file's write makes user/captures, and on PC the game's per-user folder itself, when
    // they do not exist yet (sys::fs makes parent folders on a file's first write).
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s.png", kCaptureDirectory, name);
    if (!write_png(image, path))
    {
        log::error(log::Channel::Renderer, "Could not write capture %s", path);
        return false;
    }
    return true;
}

} // namespace ember::renderer
