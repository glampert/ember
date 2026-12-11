// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_log.cpp
// Brief: The .eflg encoder and the frame log (frame_log.hpp).
// ================================================================================================

#include "ember/engine/profile/frame_log.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/time/time.hpp"

#if EMBER_ENABLE_PROFILER
    #include "ember/engine/sys/fs/async_reader.hpp"
#endif // EMBER_ENABLE_PROFILER

#include <cstring>

namespace ember::profile
{
namespace
{

static FrameLog s_frame_log;

void put_u16(u8* out, u16 value)
{
    out[0] = static_cast<u8>(value);
    out[1] = static_cast<u8>(value >> 8);
}

void put_u32(u8* out, u32 value)
{
    put_u16(out, static_cast<u16>(value));
    put_u16(out + 2, static_cast<u16>(value >> 16));
}

void put_u64(u8* out, u64 value)
{
    put_u32(out, static_cast<u32>(value));
    put_u32(out + 4, static_cast<u32>(value >> 32));
}

// The record header and room for its payload; 0 when it does not fit.
u32 begin_record(std::span<u8> out, eflg::RecordType type, u32 payload)
{
    if (payload > eflg::kMaxPayloadBytes || out.size() < eflg::kRecordHeaderBytes + payload)
    {
        return 0;
    }

    out[0] = static_cast<u8>(type);
    out[1] = 0;
    put_u16(out.data() + 2, static_cast<u16>(payload));
    return eflg::kRecordHeaderBytes + payload;
}

} // namespace

FrameLog& frame_log()
{
    return s_frame_log;
}

// ------------------------------------------------------------------------------------------------
// Encoder

namespace eflg
{

u32 write_header(std::span<u8> out, const Header& header)
{
    if (out.size() < kHeaderBytes)
    {
        return 0;
    }

    std::memset(out.data(), 0, kHeaderBytes);
    put_u32(out.data(), kMagic);
    put_u16(out.data() + 4, kVersion);
    put_u16(out.data() + 6, 0);
    out[8] = static_cast<u8>(header.platform);
    put_u32(out.data() + 12, header.cycles_per_second);
    put_u32(out.data() + 16, header.first_frame);
    return kHeaderBytes;
}

u32 write_name(std::span<u8> out, u16 id, std::string_view name)
{
    const u32 length = name.size() < kMaxNameLength ? static_cast<u32>(name.size()) : kMaxNameLength;
    const u32 bytes = begin_record(out, RecordType::Name, 3 + length);
    if (bytes == 0)
    {
        return 0;
    }

    u8* payload = out.data() + kRecordHeaderBytes;
    put_u16(payload, id);
    payload[2] = static_cast<u8>(length);
    std::memcpy(payload + 3, name.data(), length);
    return bytes;
}

u32 write_note(std::span<u8> out, u32 frame, std::string_view text)
{
    const u32 limit = kMaxPayloadBytes - 4;
    const u32 length = text.size() < limit ? static_cast<u32>(text.size()) : limit;
    const u32 bytes = begin_record(out, RecordType::Note, 4 + length);
    if (bytes == 0)
    {
        return 0;
    }

    u8* payload = out.data() + kRecordHeaderBytes;
    put_u32(payload, frame);
    std::memcpy(payload + 4, text.data(), length);
    return bytes;
}

u32 write_lost(std::span<u8> out, u64 bytes_lost)
{
    const u32 bytes = begin_record(out, RecordType::Lost, 8);
    if (bytes != 0)
    {
        put_u64(out.data() + kRecordHeaderBytes, bytes_lost);
    }
    return bytes;
}

u32 write_end(std::span<u8> out, u32 frames)
{
    const u32 bytes = begin_record(out, RecordType::End, 4);
    if (bytes != 0)
    {
        put_u32(out.data() + kRecordHeaderBytes, frames);
    }
    return bytes;
}

u32 write_frame_start(std::span<u8> out, const FrameRecord& frame)
{
    const u32 payload = frame_record_bytes(frame.marker_count, frame.counter_count) - kRecordHeaderBytes;
    const u32 bytes = begin_record(out, RecordType::Frame, payload);
    if (bytes == 0)
    {
        return 0;
    }

    u8* fixed = out.data() + kRecordHeaderBytes;
    put_u32(fixed, frame.index);
    put_u32(fixed + 4, frame.cycles);
    put_u16(fixed + 8, frame.dropped);
    put_u16(fixed + 10, frame.marker_count);
    put_u16(fixed + 12, frame.counter_count);
    put_u16(fixed + 14, frame.flags);
    return bytes;
}

void write_marker(std::span<u8> out, u32 index, const MarkerRecord& marker)
{
    u8* at = out.data() + kRecordHeaderBytes + kFrameFixedBytes + index * kMarkerBytes;
    put_u16(at, marker.name);
    at[2] = marker.depth;
    at[3] = 0;
    put_u32(at + 4, marker.begin);
    put_u32(at + 8, marker.end);
}

void write_counter(std::span<u8> out, u32 marker_count, u32 index, const CounterRecord& counter)
{
    u8* at = out.data() + kRecordHeaderBytes + kFrameFixedBytes + marker_count * kMarkerBytes + index * kCounterBytes;
    put_u16(at, counter.name);
    put_u16(at + 2, 0);
    put_u32(at + 4, counter.value);
}

} // namespace eflg

#if EMBER_ENABLE_PROFILER

// ------------------------------------------------------------------------------------------------
// FrameLog

bool FrameLog::start(const char* path, u32 buffer_kib, u32 first_frame)
{
    if (m_active)
    {
        return true;
    }

    if (!m_target.set_path(path))
    {
        log::error(log::Channel::Core, "Frame log %s: not a path under a mount", path);
        return false;
    }

    sys::AppenderConfig config;
    config.buffer_bytes = (buffer_kib == 0 ? kDefaultBufferKib : buffer_kib) * 1024u;
    config.tag = mem::Tag::Debug;
    if (!m_appender.start(config))
    {
        log::error(log::Channel::Core, "Frame log %s: the file or its writer did not start", path);
        return false;
    }

    if (!m_names.init(kMaxNames, mem::Tag::Debug))
    {
        m_appender.stop();
        return false;
    }

    eflg::Header header;
    header.cycles_per_second = time::kCyclesPerSecond;
    header.first_frame = first_frame;
    const std::span<u8> room = m_appender.reserve(eflg::kHeaderBytes);
    m_appender.commit(eflg::write_header(room, header));

    m_counter_count = 0;
    m_next_frame = first_frame;
    m_last_flushes = 0;
    m_stats = {};
    m_active = true;
    log::info(log::Channel::Core, "Frame log: %s, %u KiB halves", path, config.buffer_bytes / 1024u);
    return true;
}

void FrameLog::end_frame(const FrameView& frame)
{
    if (!m_active)
    {
        return;
    }

    // Names first: a new one is its own record, ahead of the row that uses it.
    for (const Marker& marker : frame.markers)
    {
        name_id(marker.name);
    }
    for (u32 i = 0; i < m_counter_count; ++i)
    {
        name_id(m_counters[i].name);
    }

    write_lost_if_any();

    const u32 flushes = m_appender.stats().flushes;
    eflg::FrameRecord record;
    record.index = frame.index;
    record.cycles = frame.cycles;
    record.dropped = static_cast<u16>(frame.dropped > 0xFFFFu ? 0xFFFFu : frame.dropped);
    record.marker_count = static_cast<u16>(frame.markers.size());
    record.counter_count = static_cast<u16>(m_counter_count);
    record.flags = static_cast<u16>((sys::background_writer_busy() ? eflg::kFrameWriterBusy : 0u) |
                                    (sys::fs::loaders_busy() ? eflg::kFrameLoaderBusy : 0u) |
                                    (flushes != m_last_flushes ? eflg::kFrameFlushStarted : 0u));
    m_last_flushes = flushes;

    const u32 bytes = eflg::frame_record_bytes(record.marker_count, record.counter_count);
    const std::span<u8> room = m_appender.reserve(bytes);
    if (!room.empty() && eflg::write_frame_start(room, record) == bytes)
    {
        u32 index = 0;
        for (const Marker& marker : frame.markers)
        {
            const u16* id = m_names.find(marker.name);
            eflg::write_marker(
                room, index++,
                eflg::MarkerRecord{ id != nullptr ? *id : eflg::kNoName, marker.depth, marker.begin, marker.end });
        }

        for (u32 i = 0; i < m_counter_count; ++i)
        {
            const u16* id = m_names.find(m_counters[i].name);
            eflg::write_counter(room, record.marker_count, i,
                                eflg::CounterRecord{ id != nullptr ? *id : eflg::kNoName, m_counters[i].value });
        }
        m_appender.commit(bytes);
        ++m_stats.frames;
    }
    else
    {
        m_appender.commit(0);
    }

    m_counter_count = 0;
    m_next_frame = frame.index + 1;
}

void FrameLog::note(const char* text)
{
    if (!m_active || text == nullptr)
    {
        return;
    }

    write_lost_if_any();
    const std::string_view view{ text };
    const u32 bytes = eflg::kRecordHeaderBytes + 4u + static_cast<u32>(view.size());
    const std::span<u8> room = m_appender.reserve(bytes);
    m_appender.commit(room.empty() ? 0u : eflg::write_note(room, m_next_frame, view));
}

void FrameLog::counter(const char* name, u32 value)
{
    if (!m_active)
    {
        return;
    }

    for (u32 i = 0; i < m_counter_count; ++i)
    {
        if (m_counters[i].name == name)
        {
            m_counters[i].value = value;
            return;
        }
    }

    if (m_counter_count < kMaxCounters)
    {
        m_counters[m_counter_count++] = Counter{ name, value };
    }
}

void FrameLog::stop()
{
    if (!m_active)
    {
        return;
    }

    write_lost_if_any();
    const std::span<u8> room = m_appender.reserve(eflg::kRecordHeaderBytes + 4u);
    m_appender.commit(room.empty() ? 0u : eflg::write_end(room, m_stats.frames));

    // Drained first, so the stats count the last flush too.
    m_appender.drain(10'000);
    const sys::AppenderStats appender = m_appender.stats();
    m_appender.stop();
    m_stats.bytes_dropped = appender.bytes_dropped;
    m_names.shutdown();
    m_active = false;

    log::info(log::Channel::Core,
              "Frame log: %u frames, %u names, %u flushes (%u forced), %llu bytes written, %llu dropped, slowest %u us",
              m_stats.frames, m_stats.names, appender.flushes, appender.forced_flushes,
              static_cast<unsigned long long>(appender.bytes_written),
              static_cast<unsigned long long>(appender.bytes_dropped), appender.slowest_flush_us);
}

u16 FrameLog::name_id(const char* name)
{
    if (const u16* id = m_names.find(name); id != nullptr)
    {
        return *id;
    }

    if (m_names.full())
    {
        return eflg::kNoName;
    }

    const u16 id = static_cast<u16>(m_stats.names);
    const std::string_view view{ name };
    const u32 length = view.size() < eflg::kMaxNameLength ? static_cast<u32>(view.size()) : eflg::kMaxNameLength;
    const std::span<u8> room = m_appender.reserve(eflg::kRecordHeaderBytes + 3u + length);
    if (room.empty())
    {
        m_appender.commit(0);
        return eflg::kNoName; // tried again with the next row
    }

    m_appender.commit(eflg::write_name(room, id, view));
    m_names.insert(name, id);
    ++m_stats.names;
    return id;
}

void FrameLog::write_lost_if_any()
{
    const u64 lost = m_appender.take_dropped();
    if (lost == 0)
    {
        return;
    }

    const std::span<u8> room = m_appender.reserve(eflg::kRecordHeaderBytes + 8u);
    m_appender.commit(room.empty() ? 0u : eflg::write_lost(room, lost));
}

#endif // EMBER_ENABLE_PROFILER

} // namespace ember::profile
