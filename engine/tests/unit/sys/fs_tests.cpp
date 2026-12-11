// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fs_tests.cpp
// Brief: fs (engine/sys/fs.hpp) and AsyncReader (engine/sys/fs/async_reader.hpp) on both
//        platforms: path rules and mounts, ReadFile/WriteFile, the log file, and the loader's
//        reads, gathers, priorities, cancellation and slot lifecycle.
//
// The runner's fs::init puts user/ at the executable's folder (host: under PCSX2, a fresh run
// folder per run). Every test writes under user/fs-tests/ and removes what it made.
// ================================================================================================

#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/appender.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"
#include "ember/engine/sys/fs/native.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::sys;

namespace
{

constexpr const char* kFolder = "user/fs-tests";
constexpr const char* kPatternPath = "user/fs-tests/pattern.bin";
constexpr u32 kPatternBytes = 1024 * 1024;
constexpr u8 kPoison = 0xCD;

// The byte at a file offset: position-dependent, so a read from the wrong place shows.
u8 pattern_byte(u64 offset)
{
    const u32 value = static_cast<u32>(offset) * 2654435761u;
    return static_cast<u8>((value >> 24) ^ static_cast<u32>(offset >> 13));
}

bool matches_pattern(const u8* bytes, u64 offset, u32 count)
{
    for (u32 i = 0; i < count; ++i)
    {
        if (bytes[i] != pattern_byte(offset + i))
        {
            return false;
        }
    }
    return true;
}

bool all_poison(const u8* bytes, usize count)
{
    for (usize i = 0; i < count; ++i)
    {
        if (bytes[i] != kPoison)
        {
            return false;
        }
    }
    return true;
}

u32 next_random(u32& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// A 1 MiB file of pattern bytes, written once per run (the tests share it, the last removes it).
bool ensure_pattern_file()
{
    fs::ReadFile existing;
    if (existing.open(kPatternPath) && existing.size() == kPatternBytes)
    {
        return true;
    }
    existing.close();

    fs::WriteFile file;
    if (!file.open(kPatternPath, fs::WriteMode::Truncate))
    {
        return false;
    }

    static u8 block[4096];
    for (u32 offset = 0; offset < kPatternBytes; offset += sizeof(block))
    {
        for (u32 i = 0; i < sizeof(block); ++i)
        {
            block[i] = pattern_byte(offset + i);
        }

        if (file.write(block, sizeof(block)) != sizeof(block))
        {
            return false;
        }
    }

    return file.close();
}

u8* alloc_dest(u32 bytes)
{
    u8* dest = static_cast<u8*>(mem::alloc(fs::round_up_64(bytes) + 64, mem::Tag::Tests, mem::Alignment::Align64));
    std::memset(dest, kPoison, fs::round_up_64(bytes) + 64);
    return dest;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Paths and mounts

EMBER_TEST(Fs, PathRules)
{
    EMBER_CHECK(fs::is_valid_path("data/levels/graybox.epk"));
    EMBER_CHECK(fs::is_valid_path("data/"));
    EMBER_CHECK(fs::is_valid_path("user/My Saves/slot 1.bin"));

    EMBER_CHECK(!fs::is_valid_path(nullptr));
    EMBER_CHECK(!fs::is_valid_path("/data/x"));
    EMBER_CHECK(!fs::is_valid_path("data//x"));
    EMBER_CHECK(!fs::is_valid_path("data/../x"));
    EMBER_CHECK(!fs::is_valid_path("data/./x"));
    EMBER_CHECK(!fs::is_valid_path("data/.."));
    EMBER_CHECK(!fs::is_valid_path("host:x"));
    EMBER_CHECK(!fs::is_valid_path("data\\x"));
    EMBER_CHECK(!fs::is_valid_path("data/ x"));
    EMBER_CHECK(!fs::is_valid_path("data/\tx"));
}

EMBER_TEST(Fs, MountsResolveLongestPrefix)
{
    EMBER_REQUIRE(fs::mount("fs-test/", fs::Device::Usb, "mass3:/APPS/"));
    EMBER_REQUIRE(fs::mount("fs-test/deep/", fs::Device::Hdd, "pfs0:/"));

    fs::ResolvedPath resolved;
    EMBER_REQUIRE(fs::resolve("fs-test/x.bin", resolved));
    EMBER_CHECK(resolved.path.view() == "mass3:/APPS/x.bin");
    EMBER_CHECK(resolved.device == fs::Device::Usb);
    EMBER_CHECK_EQ(resolved.root_length, 12u);

    EMBER_REQUIRE(fs::resolve("fs-test/deep/a/b", resolved));
    EMBER_CHECK(resolved.path.view() == "pfs0:/a/b");
    EMBER_CHECK(resolved.device == fs::Device::Hdd);

    EMBER_REQUIRE(fs::resolve("fs-test/deeper", resolved)); // "deeper" is not under "deep/"
    EMBER_CHECK(resolved.path.view() == "mass3:/APPS/deeper");

    EMBER_CHECK(!fs::resolve("fs-tes/x", resolved));
    EMBER_CHECK(!fs::resolve("fs-test/../x", resolved));
    EMBER_CHECK(!fs::resolve("nowhere/x", resolved));

    // Replacing a mount keeps one entry.
    EMBER_CHECK(fs::mount("fs-test/", fs::Device::Host, "host:"));
    EMBER_REQUIRE(fs::resolve("fs-test/x", resolved));
    EMBER_CHECK(resolved.path.view() == "host:x");

    // Over-long device paths fail rather than truncate.
    char long_path[300];
    std::memcpy(long_path, "fs-test/", 8);
    std::memset(long_path + 8, 'a', sizeof(long_path) - 9);
    long_path[sizeof(long_path) - 1] = '\0';
    EMBER_CHECK(!fs::resolve(long_path, resolved));

    EMBER_CHECK(fs::unmount("fs-test/"));
    EMBER_CHECK(fs::unmount("fs-test/deep/"));
    EMBER_CHECK(!fs::unmount("fs-test/"));
    EMBER_CHECK(!fs::resolve("fs-test/x", resolved));
}

EMBER_TEST(Fs, MalformedMountsAndFullTable)
{
    EMBER_CHECK(!fs::mount("no-slash", fs::Device::Host, "host:"));
    EMBER_CHECK(!fs::mount("bad/../", fs::Device::Host, "host:"));
    EMBER_CHECK(!fs::mount("ok/", fs::Device::Host, "no-separator"));
    EMBER_CHECK(!fs::mount("ok/", fs::Device::Host, ""));

    // Fill what data/ and user/ left, then one more fails.
    char prefix[16];
    u32 added = 0;
    for (u32 i = 0; i < fs::kMaxMounts; ++i)
    {
        prefix[0] = 'm';
        prefix[1] = static_cast<char>('a' + i);
        prefix[2] = '/';
        prefix[3] = '\0';
        if (!fs::mount(prefix, fs::Device::Host, "host:"))
        {
            break;
        }
        ++added;
    }

    EMBER_CHECK(added < fs::kMaxMounts); // data/ and user/ hold two entries
    EMBER_CHECK(!fs::mount("one-more/", fs::Device::Host, "host:"));

    for (u32 i = 0; i < added; ++i)
    {
        prefix[0] = 'm';
        prefix[1] = static_cast<char>('a' + i);
        prefix[2] = '/';
        prefix[3] = '\0';
        EMBER_CHECK(fs::unmount(prefix));
    }
}

// ------------------------------------------------------------------------------------------------
// ReadFile and WriteFile

EMBER_TEST(Fs, WriteAppendRead)
{
    const char* path = "user/fs-tests/round.bin";
    u8 bytes[1500];
    for (u32 i = 0; i < sizeof(bytes); ++i)
    {
        bytes[i] = pattern_byte(i);
    }

    fs::WriteFile writer;
    EMBER_REQUIRE(writer.open(path, fs::WriteMode::Truncate));
    EMBER_CHECK_EQ(writer.write(bytes, 1000), 1000u);
    EMBER_CHECK(writer.close());

    EMBER_REQUIRE(writer.open(path, fs::WriteMode::Append));
    EMBER_CHECK_EQ(writer.write(bytes + 1000, 500), 500u);
    EMBER_CHECK(writer.close());
    EMBER_CHECK(fs::exists(path));

    fs::ReadFile reader;
    EMBER_REQUIRE(reader.open(path));
    EMBER_CHECK_EQ(reader.size(), 1500ull);

    u8 back[1500] = {};
    EMBER_CHECK_EQ(reader.read(back, sizeof(back)), 1500u);
    EMBER_CHECK(std::memcmp(back, bytes, sizeof(bytes)) == 0);
    EMBER_CHECK_EQ(reader.read(back, 1), 0u); // at the end

    EMBER_REQUIRE(reader.seek(1200));
    EMBER_CHECK_EQ(reader.position(), 1200ull);
    EMBER_CHECK_EQ(reader.read(back, 1000), 300u);
    EMBER_CHECK(std::memcmp(back, bytes + 1200, 300) == 0);
    EMBER_CHECK(!reader.seek(1501));
    reader.close();

    // Truncate empties it.
    EMBER_REQUIRE(writer.open(path, fs::WriteMode::Truncate));
    EMBER_CHECK_EQ(writer.write(bytes, 10), 10u);
    EMBER_CHECK(writer.close());
    EMBER_REQUIRE(reader.open(path));
    EMBER_CHECK_EQ(reader.size(), 10ull);
    reader.close();

    EMBER_CHECK(fs::remove(path));
    EMBER_CHECK(!fs::exists(path));
}

EMBER_TEST(Fs, FlushKeepsWriting)
{
    const char* path = "user/fs-tests/flush.txt";

    fs::WriteFile writer;
    EMBER_REQUIRE(writer.open(path, fs::WriteMode::Truncate));
    EMBER_CHECK_EQ(writer.write("first ", 6), 6u);
    EMBER_CHECK(writer.flush());
    EMBER_CHECK_EQ(writer.write("second", 6), 6u);
    EMBER_CHECK(writer.close());
    EMBER_CHECK(!writer.close()); // already closed

    fs::ReadFile reader;
    EMBER_REQUIRE(reader.open(path));
    char text[16] = {};
    EMBER_CHECK_EQ(reader.read(text, sizeof(text)), 12u);
    EMBER_CHECK(std::memcmp(text, "first second", 12) == 0);
    reader.close();

    EMBER_CHECK(fs::remove(path));
}

EMBER_TEST(Fs, MissingFilesAndFolders)
{
    fs::ReadFile reader;
    EMBER_CHECK(!reader.open("user/fs-tests/no-such-file.bin"));
    EMBER_CHECK(!reader.is_open());
    EMBER_CHECK_EQ(reader.read(nullptr, 4), 0u);
    EMBER_CHECK(!fs::exists("user/fs-tests/no-such-file.bin"));
    EMBER_CHECK(!fs::remove("user/fs-tests/no-such-file.bin"));
    EMBER_CHECK(!reader.open("nowhere/x.bin"));
    EMBER_CHECK(!reader.open("user/../x.bin"));

    fs::WriteFile writer;
    EMBER_CHECK(!writer.open("nowhere/x.bin", fs::WriteMode::Truncate));
    EMBER_CHECK_EQ(writer.write("x", 1), 0u);
    EMBER_CHECK(!writer.flush());
}

EMBER_TEST(Fs, WriteMakesParentFolders)
{
    const char* path = "user/fs-tests/a/b/c.txt";

    fs::WriteFile writer;
    EMBER_REQUIRE(writer.open(path, fs::WriteMode::Truncate));
    EMBER_CHECK_EQ(writer.write("nested", 6), 6u);
    EMBER_CHECK(writer.close());
    EMBER_CHECK(fs::exists(path));

    EMBER_CHECK(!fs::remove_directory("user/fs-tests/a/b")); // not empty
    EMBER_CHECK(fs::remove(path));
    EMBER_CHECK(fs::remove_directory("user/fs-tests/a/b"));
    EMBER_CHECK(fs::remove_directory("user/fs-tests/a"));
    EMBER_CHECK(!fs::remove_directory("user/")); // a mount's root
}

#if EMBER_ENABLE_LOG

EMBER_TEST(Fs, LogFileGetsBufferedThenLiveLines)
{
    const char* path = "user/fs-tests/test.log";
    EMBER_REQUIRE(!fs::log_file_active());

    fs::begin_log_file("fs-tests/test.log");
    EMBER_REQUIRE(fs::log_file_active());
    // write_always: Release compiles log::info out.
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "buffered before user/");
    fs::detail::attach_log_file();
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "appended once live");
    EMBER_CHECK(fs::log_file_active());
    fs::end_log_file();
    EMBER_CHECK(!fs::log_file_active());

    fs::ReadFile reader;
    EMBER_REQUIRE(reader.open(path));
    char text[512] = {};
    const u32 length = reader.read(text, sizeof(text) - 1);
    reader.close();

    EMBER_CHECK(length > 0);
    EMBER_CHECK(std::strstr(text, "buffered before user/\n") != nullptr);
    EMBER_CHECK(std::strstr(text, "appended once live\n") != nullptr);
    EMBER_CHECK(std::strstr(text, "buffered") < std::strstr(text, "appended"));
    EMBER_CHECK(fs::remove(path));
}

EMBER_TEST(Fs, LogFileAsyncThenDirect)
{
    // Async from attach (the appender), Direct after detach (fs::shutdown's step): every line in
    // order, with the appender's memory and thread gone before the last ones.
    const char* path = "user/fs-tests/states.log";
    fs::begin_log_file("fs-tests/states.log");
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "line 1 boot");
    fs::detail::attach_log_file();
    EMBER_CHECK(sys::background_writer_thread() != 0);
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "line 2 async");
    fs::detail::detach_log_file();
    EMBER_CHECK(fs::log_file_active());
    EMBER_CHECK(!sys::background_writer_busy());
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "line 3 direct");
    fs::end_log_file();

    fs::ReadFile reader;
    EMBER_REQUIRE(reader.open(path));
    char text[2048] = {};
    reader.read(text, sizeof(text) - 1);
    reader.close();

    const char* one = std::strstr(text, "line 1 boot\n");
    const char* two = std::strstr(text, "line 2 async\n");
    const char* three = std::strstr(text, "line 3 direct\n");
    EMBER_CHECK(one != nullptr && two != nullptr && three != nullptr);
    EMBER_CHECK(one < two && two < three);
    EMBER_CHECK(fs::remove(path));
}

EMBER_TEST(Fs, LogFileOffWithoutUser)
{
    // A read-only data root (the disc) mounts no user/: the buffered lines are dropped and the
    // sink turns off, leaving stdout as the only log.
    const char* path = "user/fs-tests/unavailable.log";
    fs::begin_log_file("fs-tests/unavailable.log");
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "buffered, then dropped");
    fs::detail::log_file_unavailable("a test");
    EMBER_CHECK(!fs::log_file_active());
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "after: stdout only");
    fs::detail::attach_log_file(); // too late: the sink stays off
    EMBER_CHECK(!fs::log_file_active());
    fs::end_log_file();
    EMBER_CHECK(!fs::exists(path));
}

#else // !EMBER_ENABLE_LOG

EMBER_TEST(Fs, LogFileCompiledOut)
{
    // Release: --log-file asks for a file, but there is nothing to log, so none is created.
    const char* path = "user/fs-tests/release.log";
    fs::begin_log_file("fs-tests/release.log");
    EMBER_CHECK(!fs::log_file_active());
    ember::log::write_always(ember::log::Level::Info, ember::log::Channel::Test, "goes nowhere");
    fs::detail::attach_log_file();
    fs::detail::detach_log_file();
    fs::end_log_file();
    EMBER_CHECK(!fs::exists(path));
}

#endif // EMBER_ENABLE_LOG

// ------------------------------------------------------------------------------------------------
// AsyncReader

EMBER_TEST(Fs, AsyncPlainReads)
{
    EMBER_REQUIRE(ensure_pattern_file());

    fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(8, 2));
    const fs::FileId file = reader.open(kPatternPath);
    EMBER_REQUIRE(file.generation != 0);
    EMBER_CHECK_EQ(reader.file_size(file), static_cast<u64>(kPatternBytes));

    // Chunk edges, then random ranges.
    struct Range
    {
        u64 offset;
        u32 bytes;
    };
    Range ranges[40] = {
        { 0, kPatternBytes },
        { fs::kChunkBytes - 1, 2 },
        { fs::kChunkBytes, fs::kChunkBytes },
        { fs::kChunkBytes + 1, 2 * fs::kChunkBytes },
        { 3 * fs::kChunkBytes - 7, 7 },
        { kPatternBytes - 1, 1 },
    };
    u32 state = 0x1234567u;
    for (u32 i = 6; i < 40; ++i)
    {
        const u32 bytes = 1 + next_random(state) % (96 * 1024);
        ranges[i] = { next_random(state) % (kPatternBytes - bytes), bytes };
    }

    // Eight at a time, the slot count.
    for (u32 first = 0; first < 40; first += 8)
    {
        fs::Ticket tickets[8];
        u8* dests[8];
        for (u32 i = 0; i < 8; ++i)
        {
            dests[i] = alloc_dest(ranges[first + i].bytes);
            tickets[i] = reader.submit(
                { file, ranges[first + i].offset, ranges[first + i].bytes, dests[i], fs::Priority::Normal });
            EMBER_CHECK(tickets[i].valid());
        }

        for (u32 i = 0; i < 8; ++i)
        {
            const Range& range = ranges[first + i];
            reader.wait(tickets[i]);
            EMBER_CHECK(reader.poll(tickets[i]) == fs::Status::Done);
            EMBER_CHECK_EQ(reader.progress(tickets[i]), range.bytes);
            EMBER_CHECK(matches_pattern(dests[i], range.offset, range.bytes));
            EMBER_CHECK(all_poison(dests[i] + fs::round_up_64(range.bytes), 64)); // nothing past the end
            reader.release(tickets[i]);
            EMBER_CHECK(reader.poll(tickets[i]) == fs::Status::Free);
            mem::free(dests[i]);
        }
    }

    // Chunks end on 32 KiB boundaries of the file, so an unaligned 64 KiB range is three reads
    // (32767 + 32768 + 1 bytes), and continuing reads need no seek.
    const fs::AsyncReaderStats before = reader.stats();
    u8* unaligned = alloc_dest(2 * fs::kChunkBytes);
    const fs::Ticket ticket = reader.submit({ file, 1, 2 * fs::kChunkBytes, unaligned, fs::Priority::Normal });
    reader.wait(ticket);
    EMBER_CHECK(matches_pattern(unaligned, 1, 2 * fs::kChunkBytes));
    EMBER_CHECK_EQ(reader.stats().chunks - before.chunks, 3u);
    EMBER_CHECK(reader.stats().seeks - before.seeks <= 1u);
    reader.release(ticket);
    mem::free(unaligned);

    EMBER_CHECK(!reader.busy());
    reader.close(file);
    reader.shutdown();
}

EMBER_TEST(Fs, AsyncGatherPieces)
{
    EMBER_REQUIRE(ensure_pattern_file());

    fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(4, 1));
    const fs::FileId file = reader.open(kPatternPath);
    EMBER_REQUIRE(file.generation != 0);

    // Unaligned pieces with gaps, across chunk boundaries, into unaligned destinations.
    u8* block = alloc_dest(4096);
    const fs::Piece pieces[] = {
        { 100, 10, block + 1 },
        { fs::kChunkBytes - 5, 20, block + 100 },
        { fs::kChunkBytes + 40, 3000, block + 200 },
        { 5 * fs::kChunkBytes + 3, 1, block + 3300 },
    };

    const fs::Ticket ticket = reader.submit_gather(file, pieces, fs::Priority::High);
    EMBER_REQUIRE(ticket.valid());
    reader.wait(ticket);
    EMBER_CHECK(reader.poll(ticket) == fs::Status::Done);

    for (const fs::Piece& piece : pieces)
    {
        EMBER_CHECK(matches_pattern(static_cast<const u8*>(piece.dest), piece.offset, piece.bytes));
    }

    // Only the pieces were written.
    EMBER_CHECK(block[0] == kPoison && block[11] == kPoison && block[99] == kPoison && block[120] == kPoison);
    EMBER_CHECK(block[199] == kPoison && block[3200] == kPoison && block[3299] == kPoison && block[3301] == kPoison);
    reader.release(ticket);

    // The whole span read, gaps included: 5 chunks and a bit.
    EMBER_CHECK(reader.stats().bytes == 5 * fs::kChunkBytes + 4 - 100);

    mem::free(block);
    reader.close(file);
    reader.shutdown();
}

EMBER_TEST(Fs, AsyncPriorityThenOrder)
{
    EMBER_REQUIRE(ensure_pattern_file());

    fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(8, 1));
    const fs::FileId file = reader.open(kPatternPath);
    EMBER_REQUIRE(file.generation != 0);

    // Queued while paused: Low, Low, Critical, Normal, High. Each spans several chunks, and the
    // loader picks again before every chunk.
    fs::detail::set_loader_paused(reader, true);
    const fs::Priority priorities[] = { fs::Priority::Low, fs::Priority::Low, fs::Priority::Critical,
                                        fs::Priority::Normal, fs::Priority::High };
    fs::Ticket tickets[5];
    u8* dests[5];
    for (u32 i = 0; i < 5; ++i)
    {
        dests[i] = alloc_dest(3 * fs::kChunkBytes);
        tickets[i] = reader.submit({ file, i * 3 * fs::kChunkBytes, 3 * fs::kChunkBytes, dests[i], priorities[i] });
        EMBER_REQUIRE(tickets[i].valid());
    }
    EMBER_CHECK(reader.poll(tickets[0]) == fs::Status::Pending);
    EMBER_CHECK(reader.busy());
    fs::detail::set_loader_paused(reader, false);
    reader.drain();

    // Critical, High, Normal, then the two Lows in submission order.
    const u32 expected[] = { 4, 5, 1, 3, 2 };
    for (u32 i = 0; i < 5; ++i)
    {
        EMBER_CHECK_EQ(fs::detail::completion_index(reader, tickets[i]), expected[i]);
        EMBER_CHECK(matches_pattern(dests[i], i * 3 * fs::kChunkBytes, 3 * fs::kChunkBytes));
        reader.release(tickets[i]);
        mem::free(dests[i]);
    }

    reader.close(file);
    reader.shutdown();
}

EMBER_TEST(Fs, AsyncCancel)
{
    EMBER_REQUIRE(ensure_pattern_file());

    fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(4, 1));
    const fs::FileId file = reader.open(kPatternPath);
    EMBER_REQUIRE(file.generation != 0);

    // Queued: dropped without a byte written.
    fs::detail::set_loader_paused(reader, true);
    u8* queued = alloc_dest(fs::kChunkBytes);
    const fs::Ticket dropped = reader.submit({ file, 0, fs::kChunkBytes, queued, fs::Priority::Critical });
    EMBER_REQUIRE(dropped.valid());
    reader.cancel(dropped);
    EMBER_CHECK(reader.poll(dropped) == fs::Status::Free);
    fs::detail::set_loader_paused(reader, false);

    u8* other = alloc_dest(1000);
    const fs::Ticket after = reader.submit({ file, 5000, 1000, other, fs::Priority::Low });
    reader.wait(after);
    EMBER_CHECK(reader.poll(after) == fs::Status::Done);
    EMBER_CHECK(matches_pattern(other, 5000, 1000));
    EMBER_CHECK(all_poison(queued, fs::kChunkBytes));
    reader.release(after);

    // In flight: at most the chunk being read lands after cancel returns.
    u8* whole = alloc_dest(kPatternBytes);
    const fs::Ticket big = reader.submit({ file, 0, kPatternBytes, whole, fs::Priority::Normal });
    EMBER_REQUIRE(big.valid());
    while (reader.progress(big) == 0 && reader.poll(big) != fs::Status::Done)
    {
        sys::sleep_us(500);
    }

    const u32 before = reader.progress(big);
    reader.cancel(big);
    EMBER_CHECK(reader.poll(big) == fs::Status::Free);
    EMBER_CHECK(matches_pattern(whole, 0, before));
    const u32 untouched_from = before + 2 * fs::kChunkBytes;
    if (untouched_from < kPatternBytes)
    {
        EMBER_CHECK(all_poison(whole + untouched_from, kPatternBytes - untouched_from));
    }
    EMBER_CHECK(!reader.busy());

    // Cancelling again, or a finished request, is harmless.
    reader.cancel(big);
    reader.cancel(fs::Ticket{});

    mem::free(whole);
    mem::free(other);
    mem::free(queued);
    reader.close(file);
    reader.shutdown();
}

EMBER_TEST(Fs, AsyncSlotsTicketsAndFiles)
{
    EMBER_REQUIRE(ensure_pattern_file());

    fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(2, 1));
    EMBER_CHECK(reader.poll(fs::Ticket{}) == fs::Status::Free);
    EMBER_CHECK_EQ(reader.progress(fs::Ticket{}), 0u);

    EMBER_CHECK(reader.open("user/fs-tests/no-such-file.bin").generation == 0);
    const fs::FileId file = reader.open(kPatternPath);
    EMBER_REQUIRE(file.generation != 0);
    EMBER_CHECK(reader.open(kPatternPath).generation == 0); // the table holds one file

    // Two slots: the third submission is refused until one is released.
    fs::detail::set_loader_paused(reader, true);
    u8* dest = alloc_dest(3 * 1024);
    const fs::Ticket a = reader.submit({ file, 0, 1024, dest, fs::Priority::Normal });
    const fs::Ticket b = reader.submit({ file, 1024, 1024, dest + 1024, fs::Priority::Normal });
    const fs::Ticket c = reader.submit({ file, 2048, 1024, dest + 2048, fs::Priority::Normal });
    EMBER_CHECK(a.valid() && b.valid());
    EMBER_CHECK(!c.valid());
    fs::detail::set_loader_paused(reader, false);
    reader.drain();
    EMBER_CHECK(!reader.busy());

    reader.release(a);
    EMBER_CHECK(reader.poll(a) == fs::Status::Free);
    reader.release(a); // stale: nothing
    const fs::Ticket again = reader.submit({ file, 2048, 1024, dest + 2048, fs::Priority::Normal });
    EMBER_REQUIRE(again.valid());
    EMBER_CHECK(again.slot == a.slot && again.sequence != a.sequence); // a's ticket stays stale
    reader.wait(again);
    EMBER_CHECK(matches_pattern(dest, 0, 3 * 1024));
    reader.release(again);
    reader.release(b);

    // A closed file's id goes stale, and so does its size.
    reader.close(file);
    EMBER_CHECK_EQ(reader.file_size(file), 0ull);
    reader.close(file);

    mem::free(dest);
    reader.shutdown();
    EMBER_CHECK(!reader.initialized());

    // The last AsyncReader test: the shared pattern file goes.
    EMBER_CHECK(fs::remove(kPatternPath));
    EMBER_CHECK(fs::remove_directory(kFolder));
}
