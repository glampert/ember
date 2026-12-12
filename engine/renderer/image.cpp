// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image.cpp
// Brief: Captured frames and their PNG writer. See image.hpp.
//
// The PNG is the smallest valid one: 8-bit RGB (colour type 2), every row filter 0 (none), one
// IDAT holding a zlib stream (a 2-byte header, the raw deflate compression::Deflater writes, the
// rows' compression::adler32), chunk CRCs from compression::crc32. Flat test pictures deflate to a
// few kilobytes, which matters when a console writes them over USB.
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

bool write_capture(const Image& image, const char* name)
{
    sys::fs::ResolvedPath folder;
    if (!sys::fs::resolve(kCaptureDirectory, folder) ||
        (!sys::fs::directory_exists(folder) && !sys::fs::make_directory(folder)))
    {
        log::error(log::Channel::Renderer, "Could not make %s for capture %s", kCaptureDirectory, name);
        return false;
    }

    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s.png", kCaptureDirectory, name);
    return write_png(image, path);
}

} // namespace ember::renderer
