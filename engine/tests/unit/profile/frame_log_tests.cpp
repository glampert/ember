// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_log_tests.cpp
// Brief: The .eflg encoder's bytes (shared with ember-prof's tests) and the frame log through
//        user/: names once, rows, counters, notes, Lost after drops, End.
// ================================================================================================

#include "ember/engine/profile/frame_log.hpp"

#include "ember/engine/mem/ledger.hpp"
#include "ember/engine/sys/appender.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::profile;
namespace fs = ember::sys::fs;

namespace
{

// The same bytes are ember-prof's golden file (tools/crates/ember-prof/src/eflg.rs): change both
// together, with the format version.
// clang-format off
constexpr u8 kGolden[] = {
    // Header: "EFLG", version 1, flags 0, Pc, reserved, 1000 cycles a second, first frame 7.
    0x45, 0x46, 0x4C, 0x47, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0xE8, 0x03, 0x00, 0x00,
    0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    // Name 0 "update", Name 1 "n".
    0x01, 0x00, 0x09, 0x00, 0x00, 0x00, 0x06, 'u', 'p', 'd', 'a', 't', 'e',
    0x01, 0x00, 0x04, 0x00, 0x01, 0x00, 0x01, 'n',
    // Frame 7: 500 cycles, no drops, one marker, one counter, flags 4.
    0x02, 0x00, 0x24, 0x00, 0x07, 0x00, 0x00, 0x00, 0xF4, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x01, 0x00, 0x04, 0x00,
    // Marker: name 0, depth 0, 10..20. Counter: name 1, 42.
    0x00, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x2A, 0x00, 0x00, 0x00,
    // Note at frame 8 "hi", Lost 300 bytes, End after 1 frame.
    0x03, 0x00, 0x06, 0x00, 0x08, 0x00, 0x00, 0x00, 'h', 'i',
    0x04, 0x00, 0x08, 0x00, 0x2C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x05, 0x00, 0x04, 0x00, 0x01, 0x00, 0x00, 0x00,
};
// clang-format on

#if EMBER_ENABLE_PROFILER

u32 read_u16(const u8* at)
{
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8);
}

u32 read_u32(const u8* at)
{
    return read_u16(at) | (read_u16(at + 2) << 16);
}

#endif // EMBER_ENABLE_PROFILER

} // namespace

EMBER_TEST(FrameLog, EncoderGoldenBytes)
{
    u8 out[sizeof(kGolden)] = {};
    std::span<u8> rest{ out };
    u32 at = 0;
    auto advance = [&](u32 bytes)
    {
        at += bytes;
        rest = rest.subspan(bytes);
        return bytes;
    };

    eflg::Header header;
    header.platform = Platform::Pc;
    header.cycles_per_second = 1000;
    header.first_frame = 7;
    EMBER_CHECK_EQ(advance(eflg::write_header(rest, header)), eflg::kHeaderBytes);
    EMBER_CHECK_EQ(advance(eflg::write_name(rest, 0, "update")), 13u);
    EMBER_CHECK_EQ(advance(eflg::write_name(rest, 1, "n")), 8u);

    eflg::FrameRecord frame;
    frame.index = 7;
    frame.cycles = 500;
    frame.marker_count = 1;
    frame.counter_count = 1;
    frame.flags = eflg::kFrameFlushStarted;
    const u32 frame_bytes = eflg::frame_record_bytes(1, 1);
    EMBER_CHECK_EQ(eflg::write_frame_start(rest, frame), frame_bytes);
    eflg::write_marker(rest, 0, eflg::MarkerRecord{ 0, 0, 10, 20 });
    eflg::write_counter(rest, 1, 0, eflg::CounterRecord{ 1, 42 });
    advance(frame_bytes);

    EMBER_CHECK_EQ(advance(eflg::write_note(rest, 8, "hi")), 10u);
    EMBER_CHECK_EQ(advance(eflg::write_lost(rest, 300)), 12u);
    EMBER_CHECK_EQ(advance(eflg::write_end(rest, 1)), 8u);

    EMBER_CHECK_EQ(at, static_cast<u32>(sizeof(kGolden)));
    for (u32 i = 0; i < sizeof(kGolden); ++i)
    {
        if (out[i] != kGolden[i])
        {
            EMBER_CHECK_EQ(out[i], kGolden[i]);
            EMBER_CHECK_EQ(i, 0xFFFFFFFFu); // names the first differing offset
            break;
        }
    }
}

EMBER_TEST(FrameLog, RecordsThatDoNotFitWriteNothing)
{
    u8 small[12] = {};
    EMBER_CHECK_EQ(eflg::write_header(small, eflg::Header{}), 0u);
    EMBER_CHECK_EQ(eflg::write_name(small, 0, "a name too long for twelve bytes"), 0u);
    EMBER_CHECK_EQ(eflg::write_lost(std::span<u8>{ small, 11 }, 1), 0u);
    EMBER_CHECK_EQ(eflg::write_lost(small, 1), 12u);

    eflg::FrameRecord frame;
    frame.marker_count = 2;
    EMBER_CHECK_EQ(eflg::write_frame_start(small, frame), 0u);

    // A Frame record's payload is a u16: more markers than that holds are refused.
    u8 big[64] = {};
    frame.marker_count = 6000;
    EMBER_CHECK_EQ(eflg::write_frame_start(big, frame), 0u);

    // Names are clipped to 255 characters.
    char long_name[300];
    std::memset(long_name, 'x', sizeof(long_name));
    u8 name_out[300] = {};
    EMBER_CHECK_EQ(eflg::write_name(name_out, 3, std::string_view{ long_name, sizeof(long_name) }),
                   eflg::kRecordHeaderBytes + 3u + eflg::kMaxNameLength);
    EMBER_CHECK_EQ(name_out[6], 255u);
}

#if EMBER_ENABLE_PROFILER

EMBER_TEST(FrameLog, RowsThroughUserFolder)
{
    const char* path = "user/frame-log-tests/run.eflg";
    const mem::Stats debug_before = mem::tag_stats(mem::Tag::Debug);

    FrameLog log;
    EMBER_REQUIRE(log.start(path, 1, 40)); // 1 KiB halves, so drops are easy to cause

    static const char* const kUpdate = "update";
    static const char* const kRender = "render";
    Marker markers[2] = { { kUpdate, 0, 100, 0 }, { kRender, 100, 250, 0 } };

    auto feed = [&](u32 index, u32 count)
    {
        for (u32 i = 0; i < count; ++i)
        {
            log.counter("tris", index + i);
            log.counter("tris", 2 * (index + i)); // the last value wins
            log.end_frame(FrameView{ index + i, 300, 0, std::span<const Marker>{ markers } });
        }
    };

    feed(40, 3);
    log.note("checkpoint");

    // The writer held: one half goes to it, the other fills, the rest is dropped.
    sys::detail::set_background_writer_paused(true);
    feed(43, 100);
    sys::detail::set_background_writer_paused(false);
    EMBER_CHECK(sys::drain_appenders(5000));
    feed(143, 1); // a Lost record first
    const u32 logged = log.stats().frames;
    log.stop();
    EMBER_CHECK(logged < 104u);
    EMBER_CHECK(log.stats().bytes_dropped > 0u);
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Debug).count, debug_before.count);

    fs::ReadFile reader;
    EMBER_REQUIRE(reader.open(path));
    alignas(64) static u8 file[8192];
    const u32 size = reader.read(file, sizeof(file));
    reader.close();
    EMBER_REQUIRE(size > eflg::kHeaderBytes);
    EMBER_CHECK_EQ(read_u32(file), eflg::kMagic);
    EMBER_CHECK_EQ(read_u32(file + 16), 40u);

    u32 names = 0;
    u32 frames = 0;
    u32 notes = 0;
    u32 lost = 0;
    u32 end_frames = 0;
    u32 first_index = 0;
    u32 last_index = 0;
    u32 first_tris = 0;
    bool frame_after_lost = false;
    bool previous_was_lost = false;
    u32 at = eflg::kHeaderBytes;
    while (at + eflg::kRecordHeaderBytes <= size)
    {
        const u8 type = file[at];
        const u32 payload = read_u16(file + at + 2);
        const u8* body = file + at + eflg::kRecordHeaderBytes;
        EMBER_REQUIRE(at + eflg::kRecordHeaderBytes + payload <= size);

        switch (static_cast<eflg::RecordType>(type))
        {
        case eflg::RecordType::Name: ++names; break;
        case eflg::RecordType::Frame:
            if (frames == 0)
            {
                first_index = read_u32(body);
                first_tris = read_u32(body + eflg::kFrameFixedBytes + 2 * eflg::kMarkerBytes + 4);
                EMBER_CHECK_EQ(read_u16(body + 10), 2u); // markers
                EMBER_CHECK_EQ(read_u16(body + 12), 1u); // counters
                EMBER_CHECK_EQ(read_u32(body + eflg::kFrameFixedBytes + eflg::kMarkerBytes + 8), 250u);
            }
            frame_after_lost = frame_after_lost || previous_was_lost;
            last_index = read_u32(body);
            ++frames;
            break;
        case eflg::RecordType::Note: ++notes; break;
        case eflg::RecordType::Lost: ++lost; break;
        case eflg::RecordType::End: end_frames = read_u32(body); break;
        }

        previous_was_lost = static_cast<eflg::RecordType>(type) == eflg::RecordType::Lost;
        at += eflg::kRecordHeaderBytes + payload;
    }

    EMBER_CHECK_EQ(at, size);
    EMBER_CHECK_EQ(names, 3u); // update, render, tris: each once
    EMBER_CHECK_EQ(frames, logged);
    EMBER_CHECK_EQ(end_frames, logged);
    EMBER_CHECK_EQ(notes, 1u);
    EMBER_CHECK(lost >= 1u);
    EMBER_CHECK(frame_after_lost);
    EMBER_CHECK_EQ(first_index, 40u);
    EMBER_CHECK_EQ(first_tris, 80u);
    EMBER_CHECK_EQ(last_index, 143u);

    EMBER_CHECK(fs::remove(path));
    EMBER_CHECK(fs::remove_directory("user/frame-log-tests"));
}

#endif // EMBER_ENABLE_PROFILER
