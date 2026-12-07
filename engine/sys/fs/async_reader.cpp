// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: async_reader.cpp
// Brief: The background loader (engine/sys/fs/async_reader.hpp).
//
// Derived from doom3-bfg-ps2: src/ps2/system/aio.cpp. Where it handed slots between the threads
// with volatile states and DI/EI, this takes a sys::Mutex around every state change (both threads
// on PC are preemptive); the reads themselves run outside it. Each side sleeps on its own
// semaphore and the other signals it only when it is known to be asleep, so neither semaphore
// ever holds more than one signal.
// ================================================================================================

#include "ember/engine/sys/fs/async_reader.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs/native.hpp"

#include <algorithm>
#include <cstring>
#include <new>

namespace ember::sys::fs
{
namespace
{

constexpr usize kLoaderStackBytes = 16 * 1024;

bool in_queue(Status status)
{
    return status == Status::Pending || status == Status::InFlight;
}

bool is_aligned_64(const void* pointer)
{
    return (reinterpret_cast<usize>(pointer) & 63u) == 0;
}

template<typename T>
T* create_array(u32 count)
{
    T* items = static_cast<T*>(mem::alloc(sizeof(T) * count, mem::Tag::Fs, mem::alignment_for<T>()));
    for (u32 i = 0; i < count; ++i)
    {
        ::new (&items[i]) T{};
    }
    return items;
}

template<typename T>
void destroy_array(T* items, u32 count)
{
    if (items == nullptr)
    {
        return;
    }

    for (u32 i = 0; i < count; ++i)
    {
        items[i].~T();
    }
    mem::free(items);
}

} // namespace

namespace detail
{

void set_loader_paused(AsyncReader& reader, bool paused)
{
    ScopedLock lock{ reader.m_lock };
    reader.m_paused = paused;
    if (!paused)
    {
        reader.wake_loader();
    }
}

u32 completion_index(const AsyncReader& reader, Ticket ticket)
{
    ScopedLock lock{ reader.m_lock };
    const AsyncReader::Slot* slot = reader.find_slot(ticket);
    return slot != nullptr ? slot->completion : 0;
}

} // namespace detail

// ------------------------------------------------------------------------------------------------
// Lifecycle

EMBER_COLD_FN bool AsyncReader::init(u32 max_requests, u32 max_files)
{
    EMBER_VERIFY_MSG(!initialized(), "AsyncReader: init called twice");
    EMBER_VERIFY_MSG(max_requests > 0 && max_requests <= 0xFFFF && max_files > 0 && max_files <= 0xFFFF,
                     "AsyncReader: %u requests and %u files", max_requests, max_files);

    if (!m_lock.init("fs loader lock") || !m_work.init(0, 1, "fs loader work") ||
        !m_landed.init(0, 1, "fs loader landed"))
    {
        m_lock.shutdown();
        m_work.shutdown();
        m_landed.shutdown();
        return false;
    }

    m_slots = create_array<Slot>(max_requests);
    m_max_requests = max_requests;
    m_files = create_array<File>(max_files);
    m_max_files = max_files;
    m_stack = static_cast<u8*>(mem::alloc(kLoaderStackBytes, mem::Tag::Fs, mem::Alignment::Align16));
    m_staging = static_cast<u8*>(mem::alloc(kChunkBytes, mem::Tag::Fs, mem::Alignment::Align64));
    m_next_order = 0;
    m_completions = 0;
    m_reading = 0;
    m_stop = false;
    m_paused = false;
    m_loader_waiting = false;
    m_main_waiting = false;
    m_stats = {};

    const ThreadDesc<AsyncReader> desc{ "fs loader", &AsyncReader::loader_main, *this,
                                        std::span<u8>{ m_stack, kLoaderStackBytes }, ThreadPriority::Loader };
    if (!m_thread.start(desc))
    {
        log::error(log::Channel::Fs, "AsyncReader: the loader thread did not start");
        m_stop = true;
        shutdown();
        return false;
    }

    return true;
}

EMBER_COLD_FN void AsyncReader::shutdown()
{
    if (!initialized())
    {
        return;
    }

    {
        ScopedLock lock{ m_lock };
        m_stop = true;
        wake_loader();
    }
    m_thread.join();

    for (u32 i = 0; i < m_max_files; ++i)
    {
        File& file = m_files[i];
        if ((file.generation & 1u) != 0)
        {
            detail::native_close(file.native);
        }
    }

    destroy_array(m_slots, m_max_requests);
    destroy_array(m_files, m_max_files);
    mem::free(m_stack);
    mem::free(m_staging);

    m_slots = nullptr;
    m_files = nullptr;
    m_stack = nullptr;
    m_staging = nullptr;
    m_max_requests = 0;
    m_max_files = 0;

    m_landed.shutdown();
    m_work.shutdown();
    m_lock.shutdown();
}

// ------------------------------------------------------------------------------------------------
// Files

FileId AsyncReader::open(const char* path)
{
    EMBER_ASSERT(initialized());

    ResolvedPath resolved;
    if (!resolve(path, resolved))
    {
        return {};
    }

    ScopedLock lock{ m_lock };

    for (u32 i = 0; i < m_max_files; ++i)
    {
        File& file = m_files[i];
        if ((file.generation & 1u) != 0)
        {
            continue;
        }

        if (!detail::native_open(resolved, detail::OpenMode::Read, file.native))
        {
            return {};
        }

        if (!detail::native_size(file.native, file.size))
        {
            detail::native_close(file.native);
            return {};
        }

        // native_size left the position at the end.
        file.position = file.size;
        file.position_known = true;
        ++file.generation;
        return FileId{ static_cast<u16>(i), file.generation };
    }

    log::error(log::Channel::Fs, "AsyncReader: %s not opened: all %u files are open", path, m_max_files);
    return {};
}

void AsyncReader::close(FileId id)
{
    ScopedLock lock{ m_lock };

    if (id.index >= m_max_files || id.generation != m_files[id.index].generation || (id.generation & 1u) == 0)
    {
        return;
    }

#if EMBER_ENABLE_ASSERTS
    for (u32 i = 0; i < m_max_requests; ++i)
    {
        EMBER_ASSERT_MSG(m_slots[i].status == Status::Free || m_slots[i].file != id.index,
                         "AsyncReader: file closed with a request on it (cancel or drain first)");
    }
#endif // EMBER_ENABLE_ASSERTS

    File& file = m_files[id.index];
    detail::native_close(file.native);
    file.position_known = false;
    ++file.generation;
}

u64 AsyncReader::file_size(FileId id) const
{
    ScopedLock lock{ m_lock };

    if (id.index >= m_max_files || id.generation != m_files[id.index].generation || (id.generation & 1u) == 0)
    {
        return 0;
    }
    return m_files[id.index].size;
}

// ------------------------------------------------------------------------------------------------
// Requests

Ticket AsyncReader::submit(const ReadRequest& request)
{
    EMBER_ASSERT(initialized());
    ScopedLock lock{ m_lock };

    const bool open = request.file.index < m_max_files && (request.file.generation & 1u) != 0 &&
                      request.file.generation == m_files[request.file.index].generation;
    const bool in_file = open && request.bytes > 0 && request.offset <= m_files[request.file.index].size &&
                         request.bytes <= m_files[request.file.index].size - request.offset;

    if (!in_file || request.dest == nullptr || !is_aligned_64(request.dest)) [[unlikely]]
    {
        EMBER_ASSERT_MSG(false, "AsyncReader: malformed request (file %u, offset %llu, %u bytes, dest %p)",
                         request.file.index, request.offset, request.bytes, request.dest);
        return {};
    }

    for (u32 i = 0; i < m_max_requests; ++i)
    {
        Slot& slot = m_slots[i];
        if (slot.status != Status::Free)
        {
            continue;
        }

        slot.file = request.file.index;
        slot.offset = request.offset;
        slot.bytes = request.bytes;
        slot.dest = static_cast<u8*>(request.dest);
        slot.pieces = nullptr;
        slot.piece_count = 0;
        return queue(slot, request.priority);
    }

    return {};
}

Ticket AsyncReader::submit_gather(FileId file, std::span<const Piece> pieces, Priority priority)
{
    EMBER_ASSERT(initialized());
    ScopedLock lock{ m_lock };

    const bool open =
        file.index < m_max_files && (file.generation & 1u) != 0 && file.generation == m_files[file.index].generation;

    // In file order, without overlaps, inside the file.
    bool ordered = open && !pieces.empty();
    u64 end = 0;
    for (const Piece& piece : pieces)
    {
        ordered = ordered && piece.bytes > 0 && piece.dest != nullptr && piece.offset >= end;
        end = piece.offset + piece.bytes;
    }

    const u64 begin = pieces.empty() ? 0 : pieces.front().offset;
    const bool in_file = ordered && end <= m_files[file.index].size && end - begin <= 0xFFFFFFFFu;

    if (!in_file) [[unlikely]]
    {
        EMBER_ASSERT_MSG(false, "AsyncReader: malformed gather (file %u, %zu pieces)", file.index, pieces.size());
        return {};
    }

    for (u32 i = 0; i < m_max_requests; ++i)
    {
        Slot& slot = m_slots[i];
        if (slot.status != Status::Free)
        {
            continue;
        }

        slot.file = file.index;
        slot.offset = begin;
        slot.bytes = static_cast<u32>(end - begin);
        slot.dest = nullptr;
        slot.pieces = pieces.data();
        slot.piece_count = static_cast<u32>(pieces.size());
        return queue(slot, priority);
    }

    return {};
}

Status AsyncReader::poll(Ticket ticket) const
{
    ScopedLock lock{ m_lock };
    const Slot* slot = find_slot(ticket);
    return slot != nullptr ? slot->status : Status::Free;
}

u32 AsyncReader::progress(Ticket ticket) const
{
    ScopedLock lock{ m_lock };
    const Slot* slot = find_slot(ticket);
    return slot != nullptr ? slot->done : 0;
}

void AsyncReader::wait(Ticket ticket)
{
    ScopedLock lock{ m_lock };

    for (;;)
    {
        const Slot* slot = find_slot(ticket);
        if (slot == nullptr || !in_queue(slot->status))
        {
            return;
        }

        EMBER_ASSERT_MSG(!m_paused, "AsyncReader: waiting on a paused loader");
        wait_for_progress();
    }
}

void AsyncReader::release(Ticket ticket)
{
    {
        ScopedLock lock{ m_lock };
        Slot* slot = find_slot(ticket);
        if (slot == nullptr)
        {
            return;
        }

        if (!in_queue(slot->status))
        {
            free_slot(*slot);
            return;
        }

        EMBER_ASSERT_MSG(false, "AsyncReader: release of a pending request (cancel it)");
    }

    cancel(ticket);
}

void AsyncReader::cancel(Ticket ticket)
{
    ScopedLock lock{ m_lock };

    Slot* slot = find_slot(ticket);
    if (slot == nullptr)
    {
        return;
    }

    // The loader picks it no more; a chunk already being read lands first.
    slot->cancel_requested = true;
    const u32 reading = static_cast<u32>(slot - m_slots) + 1;
    while (m_reading == reading)
    {
        wait_for_progress();
    }

    free_slot(*slot);
}

void AsyncReader::drain()
{
    ScopedLock lock{ m_lock };

    for (;;)
    {
        bool queued = false;
        for (u32 i = 0; i < m_max_requests && !queued; ++i)
        {
            queued = in_queue(m_slots[i].status);
        }

        if (!queued)
        {
            return;
        }

        EMBER_ASSERT_MSG(!m_paused, "AsyncReader: draining a paused loader");
        wait_for_progress();
    }
}

bool AsyncReader::busy() const
{
    ScopedLock lock{ m_lock };

    for (u32 i = 0; i < m_max_requests; ++i)
    {
        if (in_queue(m_slots[i].status))
        {
            return true;
        }
    }
    return false;
}

AsyncReaderStats AsyncReader::stats() const
{
    ScopedLock lock{ m_lock };
    return m_stats;
}

// ------------------------------------------------------------------------------------------------
// Slots (under m_lock)

AsyncReader::Slot* AsyncReader::find_slot(Ticket ticket) const
{
    if (!ticket.valid() || ticket.slot >= m_max_requests)
    {
        return nullptr;
    }

    Slot& slot = m_slots[ticket.slot];
    return slot.sequence == ticket.sequence && slot.status != Status::Free ? &slot : nullptr;
}

// The most urgent request: the lowest priority value, then the earliest submitted.
bool AsyncReader::pick(u32& slot_index) const
{
    const Slot* best = nullptr;

    for (u32 i = 0; i < m_max_requests; ++i)
    {
        const Slot& slot = m_slots[i];
        if (!in_queue(slot.status) || slot.cancel_requested)
        {
            continue;
        }

        const bool better = best == nullptr || slot.priority < best->priority ||
                            (slot.priority == best->priority && static_cast<s32>(slot.order - best->order) < 0);
        if (better)
        {
            best = &slot;
            slot_index = i;
        }
    }

    return best != nullptr;
}

void AsyncReader::wake_loader()
{
    if (m_loader_waiting)
    {
        m_loader_waiting = false;
        m_work.signal();
    }
}

void AsyncReader::wake_main()
{
    if (m_main_waiting)
    {
        m_main_waiting = false;
        m_landed.signal();
    }
}

void AsyncReader::free_slot(Slot& slot)
{
    slot.status = Status::Free;
    slot.cancel_requested = false;
    slot.dest = nullptr;
    slot.pieces = nullptr;
    slot.piece_count = 0;
}

Ticket AsyncReader::queue(Slot& slot, Priority priority)
{
    slot.sequence = static_cast<u16>(slot.sequence + 1);
    if (slot.sequence == 0)
    {
        slot.sequence = 1;
    }

    slot.status = Status::Pending;
    slot.priority = priority;
    slot.cancel_requested = false;
    slot.order = m_next_order++;
    slot.done = 0;
    slot.completion = 0;

    wake_loader();
    return Ticket{ static_cast<u16>(&slot - m_slots), slot.sequence };
}

void AsyncReader::wait_for_progress()
{
    m_main_waiting = true;
    m_lock.unlock();
    m_landed.wait();
    m_lock.lock();
}

// ------------------------------------------------------------------------------------------------
// The loader thread: never allocates, logs, opens or closes.

void AsyncReader::loader_main(AsyncReader& self)
{
    self.loader_loop();
}

void AsyncReader::loader_loop()
{
    for (;;)
    {
        m_lock.lock();

        if (m_stop)
        {
            m_lock.unlock();
            return;
        }

        u32 index = 0;
        if (m_paused || !pick(index))
        {
            m_loader_waiting = true;
            m_lock.unlock();
            m_work.wait();
            continue;
        }

        // One chunk, ending on a 32 KiB boundary of the file: a cluster and fileXio's IOP buffer
        // take it whole.
        Slot& slot = m_slots[index];
        File& file = m_files[slot.file];
        slot.status = Status::InFlight;

        const u64 chunk_offset = slot.offset + slot.done;
        const u64 range_end = slot.offset + slot.bytes;
        const u64 boundary = (chunk_offset / kChunkBytes + 1) * kChunkBytes;
        const u32 chunk_bytes = static_cast<u32>(std::min(range_end, boundary) - chunk_offset);
        u8* const dest = slot.pieces != nullptr ? m_staging : slot.dest + slot.done;
        const bool seek = !file.position_known || file.position != chunk_offset;
        m_reading = index + 1;
        m_lock.unlock();

        // The slot's range and pieces do not change while m_reading names it: cancel waits.
        bool ok = !seek || detail::native_seek(file.native, chunk_offset);
        const s64 got = ok ? detail::native_read(file.native, dest, chunk_bytes) : -1;
        ok = ok && got == static_cast<s64>(chunk_bytes);

        if (ok && slot.pieces != nullptr)
        {
            scatter(slot, chunk_offset, chunk_bytes);
        }

        m_lock.lock();
        m_reading = 0;
        ++m_stats.chunks;
        m_stats.seeks += seek ? 1u : 0u;
        m_stats.bytes += got > 0 ? static_cast<u64>(got) : 0u;
        file.position_known = ok;
        file.position = chunk_offset + chunk_bytes;

        if (!ok)
        {
            slot.status = Status::Failed;
            slot.completion = ++m_completions;
        }
        else
        {
            slot.done += chunk_bytes;
            if (slot.done == slot.bytes)
            {
                slot.status = Status::Done;
                slot.completion = ++m_completions;
            }
        }

        wake_main();
        m_lock.unlock();
    }
}

// Copies the parts of the gather's pieces that the chunk in the staging buffer holds.
void AsyncReader::scatter(Slot& slot, u64 chunk_offset, u32 chunk_bytes) const
{
    const u64 chunk_end = chunk_offset + chunk_bytes;

    for (u32 i = 0; i < slot.piece_count; ++i)
    {
        const Piece& piece = slot.pieces[i];
        const u64 piece_end = piece.offset + piece.bytes;
        if (piece_end <= chunk_offset)
        {
            continue;
        }
        if (piece.offset >= chunk_end)
        {
            break;
        }

        const u64 from = std::max(piece.offset, chunk_offset);
        const u64 to = std::min(piece_end, chunk_end);
        std::memcpy(static_cast<u8*>(piece.dest) + (from - piece.offset), m_staging + (from - chunk_offset),
                    static_cast<usize>(to - from));
    }
}

} // namespace ember::sys::fs
