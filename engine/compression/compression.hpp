// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: compression.hpp
// Brief: Raw deflate, inflate and CRC-32 (core.md §9), over miniz. The only engine code that
//        includes miniz: save storage uses it now, packages later.
//
// Raw deflate streams (no zlib header or trailer): callers keep sizes and checksums in their own
// headers. Both coders' states come from the caller's mem::Tag and are allocated once by init(),
// so neither allocates while it works; compression is meant for loading screens and save threads,
// not frames.
// ================================================================================================
#pragma once

#include "ember/engine/mem/tag.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::compression
{

// zlib's CRC-32 (the same as Python's zlib.crc32): pass 0 to start, the previous value to continue.
u32 crc32(u32 crc, std::span<const u8> bytes);

// zlib's Adler-32 (the checksum closing a zlib stream, as Python's zlib.adler32): pass
// kAdler32Init to start, the previous value to continue.
constexpr u32 kAdler32Init = 1;
u32 adler32(u32 adler, std::span<const u8> bytes);

// The most that deflating raw_bytes can produce (incompressible input in stored blocks).
u32 deflate_bound(u32 raw_bytes);

constexpr u32 kDefaultDeflateLevel = 3; // fast, as quake2-ps2's saves; 1..9 trade time for size

class Deflater final
{
public:
    Deflater() = default;
    ~Deflater() { shutdown(); }

    Deflater(const Deflater&) = delete;
    Deflater& operator=(const Deflater&) = delete;

    // Allocates the compressor's state (about 164 KB on the EE). False when out of memory.
    bool init(mem::Tag tag, u32 level = kDefaultDeflateLevel);
    void shutdown();
    bool initialized() const { return m_state != nullptr; }

    // Deflates all of raw into out: the bytes written, or -1 when out is too small (give it
    // deflate_bound(raw.size()) bytes to always fit, or raw.size() to keep only a smaller result).
    s64 deflate(std::span<const u8> raw, std::span<u8> out);

private:
    void* m_state = nullptr; // tdefl_compressor
    u32 m_flags = 0;
};

enum class InflateStatus : u8
{
    NeedsInput, // fed so far is fine: feed more
    Done,       // the stream ended and filled the output exactly
    Failed,     // corrupt input, or output that does not match its expected size
};

// Inflates one stream into a buffer the caller sized from its own header, fed in pieces of any
// size (a file read through a small staging buffer).
class Inflater final
{
public:
    Inflater() = default;
    ~Inflater() { shutdown(); }

    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;

    // Allocates the decompressor's state (about 11 KB). False when out of memory.
    bool init(mem::Tag tag);
    void shutdown();
    bool initialized() const { return m_state != nullptr; }

    // Starts a stream whose output must be exactly out.size() bytes.
    void begin(std::span<u8> out);

    // The next piece of the stream; last when nothing follows it.
    InflateStatus feed(std::span<const u8> packed, bool last);

    // One stream at once: begin(out), then feed(packed, true). True when it filled out exactly.
    bool inflate(std::span<const u8> packed, std::span<u8> out);

    u32 produced() const { return m_produced; }

private:
    void* m_state = nullptr; // tinfl_decompressor
    std::span<u8> m_out;
    u32 m_produced = 0;
    InflateStatus m_status = InflateStatus::Failed;
};

} // namespace ember::compression
