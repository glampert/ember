// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: fs-soak: the background loader's soak test (the M2 gate: 1 GiB of random reads with
//        checksums on USB and HDD). It reads a pattern file of the right size from data/ in
//        place when there is one (a read-only disc carries it), else writes one under user/ (or
//        reuses it), then keeps eight requests in flight, plain and gathered, at mixed
//        priorities, checking every byte that lands against the pattern. The screen is green
//        while every check passes and red after a failure; the log ends with "fs-soak: PASS"
//        or "fs-soak: FAIL" and the throughput, and the program quits. Every 15 s it logs its
//        progress, writing and reading: an emulated USB drive moves ~150 KiB/s.
//
//   fs-soak [--file-mib N] [--read-mib N] [--seed N]     (defaults 64, 256, 1)
//           [--log-lines N]   N log lines a frame while it reads, inside a "log lines" profile
//                             scope: with --log-file and --frame-log, what logging costs main
//                             and the loader (the log file's appender, system.md §1.2)
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/profile/frame_profiler.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"
#include "ember/engine/time/time.hpp"

#include <span>

using namespace ember;

namespace
{

constexpr const char* kUserPatternPath = "user/fs-soak.bin";
constexpr const char* kDataPatternPath = "data/fs-soak.bin"; // the pattern is the same everywhere
constexpr u32 kInFlight = 8;
constexpr u32 kMaxRequestBytes = 128 * 1024;
constexpr u32 kMaxPieces = 6;
constexpr u32 kMaxGapBytes = 16 * 1024;
constexpr u32 kWriteBlockBytes = 64 * 1024;
constexpr u32 kHeartbeatMs = 15000;

// KiB/s in integer arithmetic (a cold report may divide 64-bit values).
u32 kib_per_second(u64 bytes, u32 ms)
{
    return ms > 0 ? static_cast<u32>((bytes / 1024u) * 1000u / ms) : 0u;
}

u32 ms_since(u64 start)
{
    return static_cast<u32>(time::ticks_to_ms(time::now() - start));
}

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

} // namespace

class FsSoak final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: fs-soak";
        config.user_folder = "fs-soak"; // PC: the pattern file stays there for the next run
        // The engine's loader (sys::fs::async_reader()), sized for the soak's requests.
        config.async_reader.enabled = true;
        config.async_reader.max_requests = kInFlight;
        config.async_reader.max_files = 1;
        return config;
    }

    bool init() override
    {
        m_file_bytes = sys::cmdline::flag_u32("--file-mib", 64) * 1024ull * 1024ull;
        m_target_bytes = sys::cmdline::flag_u32("--read-mib", 256) * 1024ull * 1024ull;
        m_random = sys::cmdline::flag_u32("--seed", 1);
        m_log_lines = sys::cmdline::flag_u32("--log-lines", 0);
        if (m_random == 0)
        {
            m_random = 1;
        }

        if (m_file_bytes < 2 * kMaxRequestBytes || m_file_bytes > 0xFFFFFFFFull)
        {
            log::error(log::Channel::Game, "fs-soak: --file-mib must be from 1 to 4095");
            return false;
        }

        if (!sys::fs::initialized() || !write_pattern_file())
        {
            return false;
        }

        m_file = reader().open(m_pattern_path);
        if (m_file.generation == 0)
        {
            log::error(log::Channel::Game, "fs-soak: %s did not open", m_pattern_path);
            return false;
        }

        for (Request& request : m_requests)
        {
            request.buffer = static_cast<u8*>(mem::alloc(kMaxRequestBytes, mem::Tag::Game, mem::Alignment::Align64));
        }

        log::info(log::Channel::Game, "fs-soak: reading %llu MiB from a %llu MiB file, %u requests in flight",
                  m_target_bytes >> 20, m_file_bytes >> 20, kInFlight);
        m_start = time::now();
        m_heartbeat = m_start;
        return true;
    }

    void update(const game::FrameInfo& frame) override
    {
        if (m_log_lines > 0 && !m_reported)
        {
            EMBER_PROFILE_SCOPE("log lines");
            for (u32 i = 0; i < m_log_lines; ++i)
            {
                log::info(log::Channel::Game, "fs-soak: log line %u of frame %u, %llu MiB checked so far", i,
                          frame.index, m_landed >> 20);
            }
        }

        for (Request& request : m_requests)
        {
            if (request.ticket.valid())
            {
                const sys::fs::Status status = reader().poll(request.ticket);
                if (status == sys::fs::Status::Pending || status == sys::fs::Status::InFlight)
                {
                    continue;
                }

                check(request, status);
                reader().release(request.ticket);
                request.ticket = {};
            }

            if (m_issued < m_target_bytes)
            {
                submit(request);
            }
        }

        if (m_issued >= m_target_bytes && !reader().busy() && !m_reported)
        {
            report();
        }
        else if (!m_reported && ms_since(m_heartbeat) >= kHeartbeatMs)
        {
            m_heartbeat = time::now();
            log::info(log::Channel::Game, "fs-soak: %llu of %llu MiB checked, %u KiB/s from the device, %u failures",
                      m_landed >> 20, m_target_bytes >> 20, kib_per_second(reader().stats().bytes, ms_since(m_start)),
                      m_failures);
        }
    }

    void render(renderer::Renderer& renderer) override
    {
        const u8 level = static_cast<u8>(0x30 + (m_landed * 0xA0 / (m_target_bytes + 1)));
        renderer.set_clear_color(m_failures == 0 ? Color::opaque(0x10, level, 0x10) : Color::opaque(0xC0, 0x10, 0x10));
    }

    void shutdown() override
    {
        if (m_file.is_open())
        {
            for (Request& request : m_requests)
            {
                reader().cancel(request.ticket);
            }
            reader().close(m_file);
            m_file = {};
        }

        for (Request& request : m_requests)
        {
            mem::free(request.buffer);
            request.buffer = nullptr;
        }
    }

private:
    struct Request
    {
        sys::fs::Ticket ticket;
        u8* buffer = nullptr;
        u64 offset = 0; // plain requests
        u32 bytes = 0;
        sys::fs::Piece pieces[kMaxPieces];
        u32 piece_count = 0; // 0: a plain request
    };

    u32 random()
    {
        m_random ^= m_random << 13;
        m_random ^= m_random >> 17;
        m_random ^= m_random << 5;
        return m_random;
    }

    // Once per run per size: a pattern file of the right size is reused, data/'s first.
    bool write_pattern_file()
    {
        for (const char* path : { kDataPatternPath, kUserPatternPath })
        {
            sys::fs::ReadFile existing;
            if (existing.open(path) && existing.size() == m_file_bytes)
            {
                log::info(log::Channel::Game, "fs-soak: reusing %s", path);
                m_pattern_path = path;
                return true;
            }
        }

        sys::fs::ResolvedPath user;
        if (!sys::fs::resolve(kUserPatternPath, user))
        {
            log::error(log::Channel::Game, "fs-soak: no %s of %llu MiB, and no user/ to write one (read-only data)",
                       kDataPatternPath, m_file_bytes >> 20);
            return false;
        }

        u8* block = static_cast<u8*>(mem::alloc(kWriteBlockBytes, mem::Tag::Game, mem::Alignment::Align64));
        sys::fs::WriteFile file;
        bool ok = file.open(kUserPatternPath, sys::fs::WriteMode::Truncate);
        const u64 start = time::now();
        u64 heartbeat = start;

        for (u64 offset = 0; ok && offset < m_file_bytes; offset += kWriteBlockBytes)
        {
            if (ms_since(heartbeat) >= kHeartbeatMs)
            {
                heartbeat = time::now();
                log::info(log::Channel::Game, "fs-soak: %llu of %llu MiB written, %u KiB/s", offset >> 20,
                          m_file_bytes >> 20, kib_per_second(offset, ms_since(start)));
            }

            for (u32 i = 0; i < kWriteBlockBytes; ++i)
            {
                block[i] = pattern_byte(offset + i);
            }
            ok = file.write(block, kWriteBlockBytes) == kWriteBlockBytes;
        }

        ok = file.close() && ok;
        mem::free(block);

        if (!ok)
        {
            log::error(log::Channel::Game, "fs-soak: writing %s failed", kUserPatternPath);
            return false;
        }

        const u32 ms = ms_since(start);
        log::info(log::Channel::Game, "fs-soak: wrote %s (%llu MiB) in %u ms (%u KiB/s)", kUserPatternPath,
                  m_file_bytes >> 20, ms, kib_per_second(m_file_bytes, ms));
        return true;
    }

    // Three in four plain, one in four gathered: 2 to 6 pieces with gaps of up to 16 KiB, all
    // inside 128 KiB, landing in the buffer at their distance from the first piece.
    void submit(Request& request)
    {
        const sys::fs::Priority priority = static_cast<sys::fs::Priority>(random() % 4);

        if (random() % 4 != 0)
        {
            request.bytes = 1 + random() % kMaxRequestBytes;
            request.offset = random() % (m_file_bytes - request.bytes + 1);
            request.piece_count = 0;
            request.ticket = reader().submit({ m_file, request.offset, request.bytes, request.buffer, priority });
            m_issued += request.bytes;
            return;
        }

        const u64 base = random() % (m_file_bytes - kMaxRequestBytes + 1);
        u64 cursor = base;
        u32 count = 2 + random() % (kMaxPieces - 1);
        request.piece_count = 0;

        for (u32 i = 0; i < count; ++i)
        {
            const u32 room = static_cast<u32>(base + kMaxRequestBytes - cursor);
            if (room < 2)
            {
                break;
            }

            const u32 bytes = 1 + random() % (room / 2);
            request.pieces[request.piece_count++] = { cursor, bytes, request.buffer + (cursor - base) };
            m_issued += bytes;
            cursor += bytes + random() % (kMaxGapBytes + 1);
            if (cursor >= base + kMaxRequestBytes)
            {
                break;
            }
        }

        request.ticket = reader().submit_gather(
            m_file, std::span<const sys::fs::Piece>{ request.pieces, request.piece_count }, priority);
    }

    void check(const Request& request, sys::fs::Status status)
    {
        bool ok = status == sys::fs::Status::Done;

        if (request.piece_count == 0)
        {
            ok = ok && matches_pattern(request.buffer, request.offset, request.bytes);
            m_landed += request.bytes;
        }
        else
        {
            for (u32 i = 0; i < request.piece_count; ++i)
            {
                const sys::fs::Piece& piece = request.pieces[i];
                ok = ok && matches_pattern(static_cast<const u8*>(piece.dest), piece.offset, piece.bytes);
                m_landed += piece.bytes;
            }
        }

        if (!ok)
        {
            ++m_failures;
            log::error(log::Channel::Game, "fs-soak: a %s request %s (%u pieces, offset %llu)",
                       request.piece_count == 0 ? "plain" : "gathered",
                       status == sys::fs::Status::Done ? "landed wrong bytes" : "failed", request.piece_count,
                       request.piece_count == 0 ? request.offset : request.pieces[0].offset);
        }
    }

    void report()
    {
        m_reported = true;

        const u32 ms = ms_since(m_start);
        const sys::fs::AsyncReaderStats stats = reader().stats();

        log::info(log::Channel::Game,
                  "fs-soak: %llu MiB checked, %llu MiB read from the device in %u ms (%u KiB/s), %u chunks, "
                  "%u seeks, %u failures",
                  m_landed >> 20, stats.bytes >> 20, ms, kib_per_second(stats.bytes, ms), stats.chunks, stats.seeks,
                  m_failures);
        log::info(log::Channel::Game, "fs-soak: %s", m_failures == 0 ? "PASS" : "FAIL");
        request_quit();
    }

    static sys::fs::AsyncReader& reader() { return sys::fs::async_reader(); }

    sys::fs::FileId m_file;
    Request m_requests[kInFlight];

    u64 m_file_bytes = 0;
    u64 m_target_bytes = 0;
    u64 m_issued = 0;
    u64 m_landed = 0;
    u64 m_start = 0;
    u64 m_heartbeat = 0;
    const char* m_pattern_path = kUserPatternPath;
    u32 m_random = 1;
    u32 m_failures = 0;
    u32 m_log_lines = 0;
    bool m_reported = false;
};

EMBER_IMPL_GAME_MAIN(FsSoak);
