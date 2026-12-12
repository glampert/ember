// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: compression.cpp
// Brief: compression.hpp over miniz's tdefl (deflate), tinfl (inflate), mz_crc32 and mz_adler32, configured by
//        miniz_config/miniz_export.h.
//
// Derived from quake2-ps2: src/ps2/save/working_set.cpp (the deflate flags and the tinfl loop).
// ================================================================================================

#include "ember/engine/compression/compression.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/mem/mem.hpp"

#include <miniz.h>

namespace ember::compression
{
namespace
{

constexpr int kRawDeflateWindowBits = -15; // negative: no zlib header
constexpr int kDefaultStrategy = 0;

tdefl_compressor* compressor(void* state)
{
    return static_cast<tdefl_compressor*>(state);
}

tinfl_decompressor* decompressor(void* state)
{
    return static_cast<tinfl_decompressor*>(state);
}

} // namespace

u32 crc32(u32 crc, std::span<const u8> bytes)
{
    return static_cast<u32>(mz_crc32(crc, bytes.data(), bytes.size()));
}

u32 adler32(u32 adler, std::span<const u8> bytes)
{
    return static_cast<u32>(mz_adler32(adler, bytes.data(), bytes.size()));
}

u32 deflate_bound(u32 raw_bytes)
{
    // miniz's mz_deflateBound: stored blocks cost 5 bytes per 31 KiB at worst, and small inputs
    // a little more than 10%.
    const u64 raw = raw_bytes;
    const u64 by_ratio = 128 + raw * 110 / 100;
    const u64 by_blocks = 128 + raw + (raw / (31 * 1024) + 1) * 5;
    const u64 bound = by_ratio > by_blocks ? by_ratio : by_blocks;
    return bound > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(bound);
}

// ------------------------------------------------------------------------------------------------
// Deflater

bool Deflater::init(mem::Tag tag, u32 level)
{
    EMBER_VERIFY_MSG(m_state == nullptr, "Deflater initialized twice");
    EMBER_VERIFY(level >= 1 && level <= 9);

    m_state = mem::try_alloc(sizeof(tdefl_compressor), tag, mem::Alignment::Align16);
    if (m_state == nullptr)
    {
        return false;
    }

    m_flags = tdefl_create_comp_flags_from_zip_params(static_cast<int>(level), kRawDeflateWindowBits, kDefaultStrategy);
    return true;
}

void Deflater::shutdown()
{
    if (m_state != nullptr)
    {
        mem::free(m_state);
        m_state = nullptr;
    }
}

s64 Deflater::deflate(std::span<const u8> raw, std::span<u8> out)
{
    EMBER_ASSERT(m_state != nullptr);

    if (tdefl_init(compressor(m_state), nullptr, nullptr, static_cast<int>(m_flags)) != TDEFL_STATUS_OKAY)
    {
        return -1;
    }

    size_t in_bytes = raw.size();
    size_t out_bytes = out.size();
    const tdefl_status status =
        tdefl_compress(compressor(m_state), raw.data(), &in_bytes, out.data(), &out_bytes, TDEFL_FINISH);

    // OKAY with all input consumed means the output ran out before the stream ended.
    if (status != TDEFL_STATUS_DONE || in_bytes != raw.size())
    {
        return -1;
    }

    return static_cast<s64>(out_bytes);
}

// ------------------------------------------------------------------------------------------------
// Inflater

bool Inflater::init(mem::Tag tag)
{
    EMBER_VERIFY_MSG(m_state == nullptr, "Inflater initialized twice");

    m_state = mem::try_alloc(sizeof(tinfl_decompressor), tag, mem::Alignment::Align16);
    if (m_state == nullptr)
    {
        return false;
    }

    return true;
}

void Inflater::shutdown()
{
    if (m_state != nullptr)
    {
        mem::free(m_state);
        m_state = nullptr;
    }

    m_out = {};
    m_produced = 0;
    m_status = InflateStatus::Failed;
}

void Inflater::begin(std::span<u8> out)
{
    EMBER_ASSERT(m_state != nullptr);

    tinfl_init(decompressor(m_state));
    m_out = out;
    m_produced = 0;
    m_status = InflateStatus::NeedsInput;
}

InflateStatus Inflater::feed(std::span<const u8> packed, bool last)
{
    EMBER_ASSERT(m_state != nullptr);
    if (m_status != InflateStatus::NeedsInput)
    {
        return m_status;
    }

    // The whole output is one buffer (no wrapping dictionary): tinfl reads its back references
    // from what it already wrote there.
    mz_uint32 flags = TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF;
    if (!last)
    {
        flags |= TINFL_FLAG_HAS_MORE_INPUT;
    }

    const u8* in = packed.data();
    size_t in_left = packed.size();
    for (;;)
    {
        size_t in_bytes = in_left;
        size_t out_bytes = m_out.size() - m_produced;
        const tinfl_status status = tinfl_decompress(decompressor(m_state), in, &in_bytes, m_out.data(),
                                                     m_out.data() + m_produced, &out_bytes, flags);
        in += in_bytes;
        in_left -= in_bytes;
        m_produced += static_cast<u32>(out_bytes);

        if (status == TINFL_STATUS_DONE)
        {
            // The stream ended: it must have filled the output exactly, with nothing after it.
            const bool exact = m_produced == m_out.size() && in_left == 0;
            m_status = exact ? InflateStatus::Done : InflateStatus::Failed;
            return m_status;
        }

        if (status == TINFL_STATUS_NEEDS_MORE_INPUT && in_left == 0)
        {
            m_status = last ? InflateStatus::Failed : InflateStatus::NeedsInput;
            return m_status;
        }

        if (status == TINFL_STATUS_HAS_MORE_OUTPUT && m_produced == m_out.size())
        {
            m_status = InflateStatus::Failed; // more output than expected
            return m_status;
        }

        if (status < TINFL_STATUS_DONE || (in_bytes == 0 && out_bytes == 0))
        {
            m_status = InflateStatus::Failed; // corrupt, or no progress
            return m_status;
        }
    }
}

bool Inflater::inflate(std::span<const u8> packed, std::span<u8> out)
{
    begin(out);
    return feed(packed, true) == InflateStatus::Done;
}

} // namespace ember::compression
