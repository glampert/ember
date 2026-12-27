// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: async_reader.hpp
// Brief: The background loader (system.md §3.3): a thread that reads requests a 32 KiB chunk at a
//        time, picking the most urgent request again before every chunk.
//
// Derived from doom3-bfg-ps2: src/ps2/system/aio.{h,cpp} (slots and tickets, chunks on 32 KiB
// boundaries of the file, gathered reads through a staging buffer, the cached file position,
// Release/Cancel/Drain). Shared by both platforms over the native layer (engine/sys/fs/native.hpp).
//
// Lifecycle of a request: submit() -> Pending -> InFlight -> Done or Failed -> release(). cancel()
// takes a request back in any state. A released or invalid ticket polls Free.
//
// The main thread owns everything here; the loader thread only reads into memory it was given, and
// never allocates, logs, opens or closes (system.md §3.4). A plain request's destination is a SIF
// DMA target: 64-byte aligned (asserted) and sized in whole 64-byte units (round_up_64). Gathered
// pieces land through the loader's staging buffer and may be anywhere.
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/thread.hpp"

#include <span>

namespace ember::sys::fs
{

constexpr u32 kChunkBytes = 32 * 1024;

constexpr u32 round_up_64(u32 bytes)
{
    return (bytes + 63u) & ~63u;
}

struct FileId
{
    u16 index = 0;
    u16 generation = 0; // 0: invalid

    bool is_open() const { return (generation & 1u) != 0; }
};

struct ReadRequest
{
    FileId file;
    u64 offset = 0;
    u32 bytes = 0;
    void* dest = nullptr; // 64-byte aligned, at least round_up_64(bytes)
    Priority priority = Priority::Normal;
};

// One destination of a gathered request. Pieces lie in file order without overlapping; the bytes
// between them are read and dropped. They stay the caller's, unchanged, until the request is Done,
// Failed or cancelled.
struct Piece
{
    u64 offset = 0;
    u32 bytes = 0;
    void* dest = nullptr;
};

struct Ticket
{
    u16 slot = 0;
    u16 sequence = 0; // 0: invalid

    bool valid() const { return sequence != 0; }
};

enum class Status : u8
{
    Free,     // a released, cancelled or invalid ticket
    Pending,  // queued, nothing read
    InFlight, // some chunks landed
    Done,     // all of it landed
    Failed,   // a seek or read failed; the destination holds nothing usable
};

struct AsyncReaderStats
{
    u64 bytes = 0;  // read from the device (a gather's whole range)
    u32 chunks = 0; // read calls
    u32 seeks = 0;  // seek calls (a chunk that continues where the last one ended needs none)
};

class AsyncReader;

// Main thread: some initialized AsyncReader has a request queued or in flight. Readers register
// themselves in init and leave in shutdown, so nobody needs a pointer to one to ask: the keyboard
// poll and the Appender's flushes back off on it (system.md §3.4).
bool loaders_busy();

namespace detail
{
// Tests: a paused loader picks nothing, so requests can be queued before any of them starts.
void set_loader_paused(AsyncReader& reader, bool paused);
// Tests: the order in which the request became Done or Failed (1 for the reader's first), or 0
// while it is pending or the ticket is stale.
u32 completion_index(const AsyncReader& reader, Ticket ticket);
} // namespace detail

// Pinned: the loader thread refers to it. The destructor shuts it down.
class AsyncReader final
{
public:
    AsyncReader() = default;
    ~AsyncReader() { shutdown(); }

    AsyncReader(const AsyncReader&) = delete;
    AsyncReader& operator=(const AsyncReader&) = delete;

    // Allocates the slots, the file table, the loader's stack and its 32 KiB staging buffer
    // (Tag::Fs), and starts the loader at ThreadPriority::Loader.
    bool init(u32 max_requests, u32 max_files);
    // Stops the loader after its current chunk (pending requests are dropped), closes the files
    // still open, and frees everything.
    void shutdown();
    bool initialized() const { return m_slots.is_initialized(); }

    // Main thread. An invalid id when the path does not open or the file table is full.
    FileId open(const char* path);
    // No request on the file may be pending (cancel or drain first): an assert.
    void close(FileId file);
    u64 file_size(FileId file) const;

    // An invalid ticket when every slot is taken (try again after a release) or, as an assert,
    // when the request is malformed (an invalid file, a range past its end, no bytes, a misaligned
    // destination).
    Ticket submit(const ReadRequest& request);
    Ticket submit_gather(FileId file, std::span<const Piece> pieces, Priority priority);

    Status poll(Ticket ticket) const;
    // Bytes of the request's range landed, from its start: pieces that end inside them are the
    // caller's again.
    u32 progress(Ticket ticket) const;
    // Sleeps until the request is Done or Failed (or the ticket is stale); the loader runs meanwhile.
    void wait(Ticket ticket);
    // Gives a Done or Failed request's slot back. A pending one is an assert: cancel it.
    void release(Ticket ticket);
    // Takes a request back whatever its state: a queued one is dropped at once, one in flight is
    // waited for (one chunk at most). The destination is the caller's again.
    void cancel(Ticket ticket);
    // Sleeps until no request is Pending or InFlight.
    void drain();

    // A request Pending or InFlight: another file call from any thread waits behind its chunk
    // (the IOP file server takes one request at a time), so the keyboard poll backs off.
    bool busy() const;
    AsyncReaderStats stats() const;

private:
    friend void detail::set_loader_paused(AsyncReader& reader, bool paused);
    friend u32 detail::completion_index(const AsyncReader& reader, Ticket ticket);

    struct File
    {
        detail::NativeFile native;
        u64 size = 0;
        u64 position = 0; // the loader's: where the next read starts
        bool position_known = false;
        u16 generation = 0; // odd while open: an id from before a close is stale

        bool is_open() const { return (generation & 1u) != 0; }
    };

    struct Slot
    {
        Status status = Status::Free;
        Priority priority = Priority::Normal;
        bool cancel_requested = false;
        u16 sequence = 0;
        u16 file = 0;
        u32 order = 0;  // submission order, for FIFO within a priority
        u64 offset = 0; // the range: a plain request's, or the gather's first to last piece
        u32 bytes = 0;
        u32 done = 0;       // bytes landed from the range's start
        u32 completion = 0; // detail::completion_index
        u8* dest = nullptr; // plain requests
        const Piece* pieces = nullptr;
        u32 piece_count = 0;
    };

    static void loader_main(AsyncReader& self);
    void loader_loop();
    void scatter(Slot& slot, u64 chunk_offset, u32 chunk_bytes) const;

    // Under m_lock.
    const Slot* find_slot(Ticket ticket) const;
    Slot* find_slot(Ticket ticket);
    bool pick(u32& slot_index) const;
    void wake_loader();
    void wake_main();
    void free_slot(Slot& slot);
    Ticket queue(Slot& slot, Priority priority);
    // Sleeps until the loader reports progress; called and returns with m_lock held.
    void wait_for_progress();

    Array<Slot> m_slots;            // max_requests, all constructed at init
    Array<File> m_files;            // max_files, all constructed at init
    mem::UniquePtr<u8[]> m_stack;   // the loader's: kLoaderStackBytes, 16-byte aligned
    mem::UniquePtr<u8[]> m_staging; // gathers land here: kChunkBytes, 64-byte aligned
    u32 m_next_order = 0;
    u32 m_completions = 0;
    u32 m_reading = 0; // the slot index + 1 whose chunk is being read; 0: none

    bool m_stop = false;
    bool m_paused = false;
    bool m_loader_waiting = false;
    bool m_main_waiting = false;

    AsyncReaderStats m_stats;

    mutable Mutex m_lock;
    Semaphore m_work;   // the loader's: something to read (at most one signal pending)
    Semaphore m_landed; // the main thread's: a chunk landed (at most one signal pending)
    Thread m_thread;
};

// The engine's own reader (D-68): game::run starts it when game::Config::async_reader or assets
// ask for it, after fs::init, and stops it after the game's shutdown. Games, the asset manager and
// fs-soak read through it; tests make readers of their own.
bool init_async_reader(u32 max_requests, u32 max_files);
void shutdown_async_reader();
bool async_reader_initialized();
AsyncReader& async_reader(); // started: an assert

} // namespace ember::sys::fs
