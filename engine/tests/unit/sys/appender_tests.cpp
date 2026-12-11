// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: appender_tests.cpp
// Brief: sys::Appender and the BackgroundWriter (engine/sys/appender.hpp): the flush policy, bytes
//        across half swaps, drops while the writer is held, failures, and the loader gate.
// ================================================================================================

#include "ember/engine/sys/appender.hpp"

#include "ember/engine/mem/ledger.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"
#include "ember/engine/sys/fs/file_target.hpp"
#include "ember/engine/test/test.hpp"

#include <cstdio>
#include <cstring>

using namespace ember;
namespace fs = ember::sys::fs;
using sys::detail::FlushDecision;
using sys::detail::FlushInputs;

namespace
{

// Records every flush into a fixed buffer: written on the writer's thread, read after a drain.
class MemoryTarget final : public sys::AppendTarget
{
public:
    bool begin() override
    {
        size = 0;
        writes = 0;
        ++begins;
        return !refuse_begin;
    }

    bool write(std::span<const u8> bytes) override
    {
        ++writes;
        if (fail_writes || size + bytes.size() > sizeof(data))
        {
            return false;
        }
        std::memcpy(data + size, bytes.data(), bytes.size());
        size += static_cast<u32>(bytes.size());
        return true;
    }

    void end() override { ++ends; }

    bool yields_to_loader() const override { return yields; }

    bool matches(const char* text) const
    {
        const usize length = std::strlen(text);
        return length == size && std::memcmp(data, text, length) == 0;
    }

    u8 data[8192] = {};
    u32 size = 0;
    u32 writes = 0;
    u32 begins = 0;
    u32 ends = 0;
    bool refuse_begin = false;
    bool fail_writes = false;
    bool yields = true;
};

std::span<const u8> bytes_of(const char* text)
{
    return std::span<const u8>{ reinterpret_cast<const u8*>(text), std::strlen(text) };
}

FlushInputs inputs(u32 filled, u32 capacity)
{
    FlushInputs in;
    in.filled = filled;
    in.capacity = capacity;
    return in;
}

sys::AppenderConfig small_config(u32 interval_ms = 60'000)
{
    sys::AppenderConfig config;
    config.buffer_bytes = 256; // the smallest half
    config.tag = mem::Tag::Debug;
    config.flush_interval_ms = interval_ms;
    return config;
}

} // namespace

EMBER_TEST(Appender, FlushPolicy)
{
    // Nothing to write, or a half already in flight: wait.
    EMBER_CHECK(sys::detail::decide_flush(inputs(0, 1024)) == FlushDecision::Wait);
    FlushInputs in_flight = inputs(1024, 1024);
    in_flight.in_flight = true;
    EMBER_CHECK(sys::detail::decide_flush(in_flight) == FlushDecision::Wait);

    // Due at half full, or when the oldest byte is older than the interval.
    EMBER_CHECK(sys::detail::decide_flush(inputs(511, 1024)) == FlushDecision::Wait);
    EMBER_CHECK(sys::detail::decide_flush(inputs(512, 1024)) == FlushDecision::Start);
    FlushInputs old = inputs(10, 1024);
    old.interval_elapsed = true;
    EMBER_CHECK(sys::detail::decide_flush(old) == FlushDecision::Start);

    // A busy loader holds a due flush back, unless the target does not yield to it.
    FlushInputs busy = inputs(512, 1024);
    busy.loader_busy = true;
    EMBER_CHECK(sys::detail::decide_flush(busy) == FlushDecision::Wait);
    busy.yields_to_loader = false;
    EMBER_CHECK(sys::detail::decide_flush(busy) == FlushDecision::Start);

    // At 7/8 full it starts anyway, forced when the loader is busy.
    FlushInputs nearly_full = inputs(895, 1024);
    nearly_full.loader_busy = true;
    EMBER_CHECK(sys::detail::decide_flush(nearly_full) == FlushDecision::Wait);
    nearly_full.filled = 896;
    EMBER_CHECK(sys::detail::decide_flush(nearly_full) == FlushDecision::Force);
    nearly_full.loader_busy = false;
    EMBER_CHECK(sys::detail::decide_flush(nearly_full) == FlushDecision::Start);
}

EMBER_TEST(Appender, NothingAllocatedBeforeStart)
{
    const mem::Stats debug_before = mem::tag_stats(mem::Tag::Debug);
    const mem::Stats fs_before = mem::tag_stats(mem::Tag::Fs);

    MemoryTarget target;
    sys::Appender appender{ target };
    EMBER_CHECK(!appender.append(bytes_of("before start")));
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Debug).count, debug_before.count);
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Fs).count, fs_before.count);
    EMBER_CHECK(!sys::background_writer_busy());
    EMBER_CHECK_EQ(target.begins, 0u);

    // A target that refuses to begin leaves nothing behind either.
    target.refuse_begin = true;
    EMBER_CHECK(!appender.start(small_config()));
    EMBER_CHECK(!appender.started());
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Debug).count, debug_before.count);
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Fs).count, fs_before.count);
}

EMBER_TEST(Appender, BytesArriveInOrderAcrossSwaps)
{
    MemoryTarget target;
    sys::Appender appender{ target };
    EMBER_REQUIRE(appender.start(small_config()));
    EMBER_CHECK(sys::background_writer_thread() != 0);

    // 300 lines of 10 bytes through 256-byte halves: many swaps, every byte once and in order.
    char expected[4096] = {};
    u32 expected_size = 0;
    for (u32 i = 0; i < 300; ++i)
    {
        char line[16];
        std::snprintf(line, sizeof(line), "line %04u\n", i);
        std::memcpy(expected + expected_size, line, 10);
        expected_size += 10;

        // Waiting out each flush: this test is about order, not drops.
        if (!appender.append(bytes_of(line)))
        {
            EMBER_REQUIRE(appender.drain(5000));
            EMBER_REQUIRE(appender.append(bytes_of(line)));
            appender.take_dropped();
        }
    }

    EMBER_CHECK(appender.drain(5000));
    EMBER_CHECK_EQ(target.size, expected_size);
    EMBER_CHECK(std::memcmp(target.data, expected, expected_size) == 0);

    const sys::AppenderStats stats = appender.stats();
    EMBER_CHECK(stats.flushes >= 3u);
    EMBER_CHECK_EQ(stats.bytes_written, static_cast<u64>(expected_size));
    EMBER_CHECK_EQ(target.writes, stats.flushes);

    appender.stop();
    EMBER_CHECK_EQ(target.ends, 1u);
    EMBER_CHECK(!appender.started());
}

EMBER_TEST(Appender, ReserveWritesInPlace)
{
    MemoryTarget target;
    sys::Appender appender{ target };
    EMBER_REQUIRE(appender.start(small_config()));

    const std::span<u8> room = appender.reserve(5);
    EMBER_REQUIRE(room.size() == 5u);
    std::memcpy(room.data(), "abcXY", 5);
    appender.commit(3); // only "abc"

    EMBER_CHECK(appender.reserve(1000).empty()); // more than a half: dropped
    appender.commit(0);
    EMBER_CHECK_EQ(appender.take_dropped(), 1000ull);
    EMBER_CHECK_EQ(appender.take_dropped(), 0ull);

    EMBER_CHECK(appender.drain(5000));
    EMBER_CHECK(target.matches("abc"));
    appender.stop();
}

EMBER_TEST(Appender, TwoAppendersShareTheWriter)
{
    MemoryTarget first;
    MemoryTarget second;
    sys::Appender a{ first };
    sys::Appender b{ second };
    EMBER_REQUIRE(a.start(small_config()));
    EMBER_REQUIRE(b.start(small_config()));

    for (u32 i = 0; i < 10; ++i)
    {
        EMBER_CHECK(a.append(bytes_of("A")));
        EMBER_CHECK(b.append(bytes_of("bb")));
    }

    // The writer's thread stays up while either appender is started.
    a.stop();
    EMBER_CHECK(first.matches("AAAAAAAAAA"));
    EMBER_CHECK(b.append(bytes_of("!")));
    EMBER_CHECK(b.drain(5000));
    EMBER_CHECK(second.matches("bbbbbbbbbbbbbbbbbbbb!"));
    b.stop();
}

EMBER_TEST(Appender, DropsWhileTheWriterIsHeld)
{
    MemoryTarget target;
    sys::Appender appender{ target };
    EMBER_REQUIRE(appender.start(small_config()));
    sys::detail::set_background_writer_paused(true);

    // One half goes to the writer, which holds it; the other fills; the rest is dropped.
    char block[64];
    std::memset(block, 'x', sizeof(block));
    const std::span<const u8> chunk{ reinterpret_cast<const u8*>(block), sizeof(block) };
    u32 accepted = 0;
    u32 dropped = 0;
    for (u32 i = 0; i < 12; ++i)
    {
        if (appender.append(chunk))
        {
            ++accepted;
        }
        else
        {
            ++dropped;
        }
    }

    // Half full after two chunks: that half goes to the (held) writer. Four more fill the other,
    // and the last six find no room.
    EMBER_CHECK_EQ(accepted, 6u);
    EMBER_CHECK_EQ(dropped, 6u);
    EMBER_CHECK(sys::background_writer_busy());
    EMBER_CHECK_EQ(appender.take_dropped(), 6ull * 64u);

    // A drain cannot finish while the writer is held.
    EMBER_CHECK(!appender.drain(50));

    sys::detail::set_background_writer_paused(false);
    EMBER_CHECK(appender.drain(5000));
    EMBER_CHECK_EQ(target.size, 6u * 64u);

    const sys::AppenderStats stats = appender.stats();
    EMBER_CHECK_EQ(stats.bytes_dropped, 6ull * 64u);
    EMBER_CHECK_EQ(stats.flushes, 2u);
    appender.stop();
    EMBER_CHECK(!sys::background_writer_busy());
}

EMBER_TEST(Appender, AFailedWriteTurnsItOff)
{
    MemoryTarget target;
    target.fail_writes = true;
    sys::Appender appender{ target };
    EMBER_REQUIRE(appender.start(small_config()));

    EMBER_CHECK(appender.append(bytes_of("lost")));
    EMBER_CHECK(!appender.drain(5000));
    EMBER_CHECK(appender.failed());

    // Off for good: what follows is discarded, and a drain keeps saying so.
    target.fail_writes = false;
    appender.append(bytes_of("also lost"));
    EMBER_CHECK(!appender.drain(5000));
    EMBER_CHECK_EQ(target.size, 0u);
    appender.stop();
}

EMBER_TEST(Appender, IntervalFlushesOnUpdate)
{
    MemoryTarget target;
    sys::Appender appender{ target };
    EMBER_REQUIRE(appender.start(small_config(0))); // every byte is already old

    EMBER_CHECK(appender.append(bytes_of("tick")));
    EMBER_CHECK_EQ(appender.stats().flushes, 1u); // due at once: the commit started it
    sys::update_appenders();
    EMBER_CHECK(appender.drain(5000));
    EMBER_CHECK(target.matches("tick"));
    appender.stop();
}

EMBER_TEST(Appender, FlushesWaitForTheLoader)
{
    // A file to read, and a reader whose loader is paused with a request queued.
    const char* path = "user/appender-tests/read.bin";
    {
        fs::WriteFile file;
        EMBER_REQUIRE(file.open(path, fs::WriteMode::Truncate));
        u8 bytes[256] = {};
        EMBER_REQUIRE(file.write(bytes, sizeof(bytes)) == sizeof(bytes));
        EMBER_REQUIRE(file.close());
    }

    EMBER_CHECK(!fs::loaders_busy());
    fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(2, 1));
    const fs::FileId file = reader.open(path);
    EMBER_REQUIRE(file.generation != 0);

    alignas(64) static u8 dest[256];
    fs::detail::set_loader_paused(reader, true);
    const fs::Ticket ticket = reader.submit(fs::ReadRequest{ file, 0, 256, dest, fs::Priority::Normal });
    EMBER_REQUIRE(ticket.valid());
    EMBER_CHECK(fs::loaders_busy());

    // Due at once (interval 0), but held back by the busy loader...
    MemoryTarget yielding;
    sys::Appender held{ yielding };
    EMBER_REQUIRE(held.start(small_config(0)));
    EMBER_CHECK(held.append(bytes_of("waits")));
    sys::update_appenders();
    EMBER_CHECK_EQ(held.stats().flushes, 0u);

    // ...unlike a target that does not share the loader's device.
    MemoryTarget independent;
    independent.yields = false;
    sys::Appender free_running{ independent };
    EMBER_REQUIRE(free_running.start(small_config(0)));
    EMBER_CHECK(free_running.append(bytes_of("goes")));
    EMBER_CHECK_EQ(free_running.stats().flushes, 1u);

    // The read lands; the next update flushes.
    fs::detail::set_loader_paused(reader, false);
    reader.wait(ticket);
    reader.release(ticket);
    EMBER_CHECK(!fs::loaders_busy());
    sys::update_appenders();
    EMBER_CHECK_EQ(held.stats().flushes, 1u);

    EMBER_CHECK(held.drain(5000));
    EMBER_CHECK(free_running.drain(5000));
    EMBER_CHECK(yielding.matches("waits"));
    EMBER_CHECK(independent.matches("goes"));
    held.stop();
    free_running.stop();

    reader.close(file);
    reader.shutdown();
    EMBER_CHECK(!fs::loaders_busy());
    EMBER_CHECK(fs::remove(path));
    EMBER_CHECK(fs::remove_directory("user/appender-tests"));
}

// ------------------------------------------------------------------------------------------------
// FileTarget

EMBER_TEST(Appender, FileTargetAppendsThroughUser)
{
    const char* path = "user/appender-tests/lines.txt";
    fs::FileTarget target;
    EMBER_REQUIRE(target.set_path(path));
    sys::Appender appender{ target };
    EMBER_REQUIRE(appender.start(small_config()));

    char expected[2048] = {};
    u32 expected_size = 0;
    for (u32 i = 0; i < 100; ++i)
    {
        char line[16];
        std::snprintf(line, sizeof(line), "row %03u\n", i);
        const u32 length = static_cast<u32>(std::strlen(line));
        std::memcpy(expected + expected_size, line, length);
        expected_size += length;
        if (!appender.append(bytes_of(line)))
        {
            EMBER_REQUIRE(appender.drain(5000));
            EMBER_REQUIRE(appender.append(bytes_of(line)));
        }
    }
    appender.stop();

    fs::ReadFile reader;
    EMBER_REQUIRE(reader.open(path));
    char text[2048] = {};
    EMBER_CHECK_EQ(reader.read(text, sizeof(text)), expected_size);
    reader.close();
    EMBER_CHECK(std::memcmp(text, expected, expected_size) == 0);

    EMBER_CHECK(fs::remove(path));
    EMBER_CHECK(fs::remove_directory("user/appender-tests"));
}

EMBER_TEST(Appender, FileTargetWriteFaultTurnsItOff)
{
    const char* path = "user/appender-tests/fault.txt";
    fs::FileTarget target;
    EMBER_REQUIRE(target.set_path(path));
    sys::Appender appender{ target };
    EMBER_REQUIRE(appender.start(small_config()));

    // Set only while nothing writes: the writer is idle until the drain.
    const fs::detail::WriteFault fault{ 3, true, fs::Device::Count };
    fs::detail::set_write_fault(&fault);
    EMBER_CHECK(appender.append(bytes_of("a longer line than the fault allows\n")));
    EMBER_CHECK(!appender.drain(5000));
    EMBER_CHECK(appender.failed());
    fs::detail::set_write_fault(nullptr);
    appender.stop();

    EMBER_CHECK(fs::remove(path));
    EMBER_CHECK(fs::remove_directory("user/appender-tests"));
}
