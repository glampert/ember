// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card.cpp
// Brief: PC's memory cards (engine/sys/fs/memory_card.hpp): none for games; for tests, virtual
//        cards in folders that answer the way libmc does (memory_card_tracker.hpp), so the card
//        paths of fs and save storage run under ASan.
//
// A virtual card answers a probe as a console's card would: -1 then 0 after it was installed (a
// new card), -2 while unformatted, no card (-11) when pulled. Its files are host files under its
// folder; the card keeps a table of what it holds for its free space, and MCMAN's three handles
// are enforced. Nothing here is fast or meant to be: it is test scaffolding.
// ================================================================================================

#include "ember/engine/pc/sys/fs/memory_card.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/sys/fs/memory_card.hpp"
#include "ember/engine/sys/fs/memory_card_tracker.hpp"
#include "ember/engine/sys/thread.hpp"

#include <cstdio>
#include <cstring>
#include <string_view>

namespace ember::sys::fs
{
namespace
{

using detail::VirtualMemoryCard;

constexpr s32 kResultNoCard = -11;
constexpr s32 kResultChangedCard = -1;
constexpr s32 kResultNoFormat = -2;
constexpr s32 kResultFailed = -5;
constexpr s32 kTypePs1 = 1;
constexpr u32 kMaxOpenFiles = 3;

struct Slot
{
    VirtualMemoryCard* card = nullptr;
    bool inserted = false; // installed since the last probe: answer -1 first
    detail::MemoryCardTracker tracker;
};

struct OpenFile
{
    std::FILE* file = nullptr;
    VirtualMemoryCard* card = nullptr;
    u32 entry = 0;
    bool writing = false;
};

static Slot s_slots[kMemoryCardPorts];
static OpenFile s_open[kMaxOpenFiles];
static Mutex s_lock;
static bool s_mounted = false;

void ensure_lock()
{
    if (!s_lock.valid())
    {
        s_lock.init("virtual memory cards");
    }
}

u32 entry_cost(const VirtualMemoryCard::Entry& entry)
{
    return entry.is_directory ? kMemoryCardDirectoryCost : memory_card_file_cost(entry.bytes);
}

u32 used_bytes(const VirtualMemoryCard& card)
{
    u32 used = 0;
    for (u32 i = 0; i < card.entry_count; ++i)
    {
        used += entry_cost(card.entries[i]);
    }
    return used;
}

u32 free_bytes(const VirtualMemoryCard& card)
{
    const u32 used = used_bytes(card);
    return used < card.capacity_bytes ? card.capacity_bytes - used : 0;
}

// "mc0:/A/b" -> slot 0, "A/b". Null when not a card path.
const char* split_card_path(const char* device_path, u32& slot)
{
    if (std::strncmp(device_path, "mc", 2) != 0 || (device_path[2] != '0' && device_path[2] != '1') ||
        device_path[3] != ':')
    {
        return nullptr;
    }

    slot = static_cast<u32>(device_path[2] - '0');
    const char* path = device_path + 4;
    while (*path == '/')
    {
        ++path;
    }
    return path;
}

VirtualMemoryCard* ready_card(u32 slot)
{
    VirtualMemoryCard* card = s_slots[slot].card;
    return card != nullptr && card->state == MemoryCardState::Ready ? card : nullptr;
}

s32 find_entry(const VirtualMemoryCard& card, std::string_view path)
{
    for (u32 i = 0; i < card.entry_count; ++i)
    {
        if (card.entries[i].path.view() == path)
        {
            return static_cast<s32>(i);
        }
    }
    return -1;
}

s32 add_entry(VirtualMemoryCard& card, std::string_view path, bool is_directory)
{
    const s32 existing = find_entry(card, path);
    if (existing >= 0)
    {
        return existing;
    }

    if (card.entry_count == VirtualMemoryCard::kMaxEntries)
    {
        return -1;
    }

    VirtualMemoryCard::Entry& entry = card.entries[card.entry_count];
    entry.path.assign(path);
    entry.bytes = 0;
    entry.is_directory = is_directory;
    return static_cast<s32>(card.entry_count++);
}

void drop_entry(VirtualMemoryCard& card, u32 index)
{
    for (u32 i = index + 1; i < card.entry_count; ++i)
    {
        card.entries[i - 1] = card.entries[i];
    }
    --card.entry_count;
}

bool host_path(const VirtualMemoryCard& card, const char* card_path, PathString& out)
{
    return out.assign(card.folder.view()) && out.append(card_path) && !out.truncated();
}

// What a probe of the slot answers, as libmc's mcGetInfo would: result, type, free clusters.
void answer(Slot& slot, s32& result, s32& type, s32& free_clusters)
{
    type = detail::kMemoryCardTypePs2;
    free_clusters = 0;

    if (slot.card == nullptr)
    {
        result = kResultNoCard;
        type = 0;
        return;
    }

    switch (slot.card->state)
    {
    case MemoryCardState::Unformatted: result = kResultNoFormat; return;
    case MemoryCardState::NotPs2Card:
        result = 0;
        type = kTypePs1;
        return;
    case MemoryCardState::Error: result = kResultFailed; return;
    default: break;
    }

    if (slot.inserted)
    {
        slot.inserted = false;
        result = kResultChangedCard;
        return;
    }

    result = 0;
    free_clusters = static_cast<s32>(free_bytes(*slot.card) / kMemoryCardClusterBytes);
}

MemoryCardInfo probe_locked(MemoryCardPort port)
{
    Slot& slot = s_slots[memory_card_index(port)];
    for (u32 attempt = 0; attempt < detail::kMemoryCardProbeAttempts; ++attempt)
    {
        s32 result = 0;
        s32 type = 0;
        s32 free_clusters = 0;
        answer(slot, result, type, free_clusters);
        if (detail::card_tracker_apply(slot.tracker, result, type, free_clusters) == detail::MemoryCardProbeStep::Done)
        {
            return detail::card_tracker_info(slot.tracker, port);
        }
    }

    detail::card_tracker_unsettled(slot.tracker);
    return detail::card_tracker_info(slot.tracker, port);
}

} // namespace

bool start_memory_cards()
{
    ensure_lock();
    return true;
}

bool memory_cards_started()
{
    return true;
}

MemoryCardInfo probe_memory_card(MemoryCardPort port)
{
    ensure_lock();
    ScopedLock lock{ s_lock };
    return probe_locked(port);
}

bool format_memory_card(MemoryCardPort port, u32 generation)
{
    ensure_lock();
    ScopedLock lock{ s_lock };

    const MemoryCardInfo before = probe_locked(port);
    VirtualMemoryCard* card = s_slots[memory_card_index(port)].card;
    if (card == nullptr || before.state != MemoryCardState::Unformatted || before.generation != generation)
    {
        return false;
    }

    // Newest first: files before the folders holding them.
    while (card->entry_count > 0)
    {
        PathString path;
        host_path(*card, card->entries[card->entry_count - 1].path.c_str(), path);
        if (card->entries[card->entry_count - 1].is_directory)
        {
            detail::native_remove_directory(path.c_str());
        }
        else
        {
            detail::native_remove(path.c_str());
        }
        --card->entry_count;
    }

    card->state = MemoryCardState::Ready;
    detail::card_tracker_formatted(s_slots[memory_card_index(port)].tracker);
    probe_locked(port);
    return true;
}

void settle_memory_cards()
{
    // Only PCSX2 holds a written card busy (memory_card.hpp).
}

namespace detail
{

void install_virtual_memory_card(MemoryCardPort port, VirtualMemoryCard* card)
{
    ensure_lock();
    if (!s_mounted)
    {
        mount(memory_card_prefix(MemoryCardPort::Port0), Device::MemoryCard, memory_card_root(MemoryCardPort::Port0));
        mount(memory_card_prefix(MemoryCardPort::Port1), Device::MemoryCard, memory_card_root(MemoryCardPort::Port1));
        s_mounted = true;
    }

    ScopedLock lock{ s_lock };
    for (const OpenFile& open : s_open)
    {
        EMBER_VERIFY_MSG(open.file == nullptr || open.card != s_slots[memory_card_index(port)].card,
                         "a virtual memory card was pulled with a file open");
    }

    Slot& slot = s_slots[memory_card_index(port)];
    slot.card = card;
    slot.inserted = card != nullptr;
}

MemoryCardPath virtual_card_path(const char* device_path, PathString& out)
{
    u32 slot = 0;
    const char* card_path = split_card_path(device_path, slot);
    if (card_path == nullptr)
    {
        return MemoryCardPath::NotCard;
    }

    ensure_lock();
    ScopedLock lock{ s_lock };
    const VirtualMemoryCard* card = ready_card(slot);
    return card != nullptr && host_path(*card, card_path, out) ? MemoryCardPath::Mapped : MemoryCardPath::Unavailable;
}

bool virtual_card_open(const ResolvedPath& path, OpenMode mode, NativeFile& out)
{
    u32 slot = 0;
    const char* card_path = split_card_path(path.path.c_str(), slot);
    if (card_path == nullptr)
    {
        return false;
    }

    ensure_lock();
    ScopedLock lock{ s_lock };
    VirtualMemoryCard* card = ready_card(slot);
    PathString host;
    if (card == nullptr || !host_path(*card, card_path, host))
    {
        return false;
    }

    OpenFile* free_handle = nullptr;
    for (OpenFile& open : s_open)
    {
        if (open.file == nullptr && free_handle == nullptr)
        {
            free_handle = &open;
        }
    }
    if (free_handle == nullptr)
    {
        return false; // MCMAN's three handles
    }

    s32 entry = find_entry(*card, card_path);
    if (mode != OpenMode::Read)
    {
        entry = add_entry(*card, card_path, false);
        if (entry < 0 || memory_card_file_cost(0) > free_bytes(*card) + entry_cost(card->entries[entry]))
        {
            return false;
        }
    }

    const char* flags = mode == OpenMode::Read ? "rb" : (mode == OpenMode::Truncate ? "wb" : "ab");
    std::FILE* file = std::fopen(host.c_str(), flags);
    if (file == nullptr)
    {
        return false;
    }

    if (mode == OpenMode::Truncate)
    {
        card->entries[entry].bytes = 0;
    }

    free_handle->file = file;
    free_handle->card = card;
    free_handle->entry = entry >= 0 ? static_cast<u32>(entry) : 0;
    free_handle->writing = mode != OpenMode::Read;
    out.file = file;
    out.device = Device::MemoryCard;
    return true;
}

bool virtual_card_close(NativeFile& file)
{
    ScopedLock lock{ s_lock };
    for (OpenFile& open : s_open)
    {
        if (open.file == file.file)
        {
            open = {};
        }
    }

    const bool closed = std::fclose(static_cast<std::FILE*>(file.file)) == 0;
    file.file = nullptr;
    return closed;
}

s64 virtual_card_write(NativeFile& file, const void* src, u32 bytes)
{
    ScopedLock lock{ s_lock };
    for (OpenFile& open : s_open)
    {
        if (open.file != file.file || !open.writing)
        {
            continue;
        }

        VirtualMemoryCard::Entry& entry = open.card->entries[open.entry];
        const u32 grown = entry.bytes + bytes;
        const u32 more = memory_card_file_cost(grown) - memory_card_file_cost(entry.bytes);
        if (open.card->state != MemoryCardState::Ready || more > free_bytes(*open.card))
        {
            return -1; // a full card (or a card pulled from under the file)
        }

        const usize wrote = std::fwrite(src, 1, bytes, open.file);
        entry.bytes += static_cast<u32>(wrote);
        return wrote == bytes ? static_cast<s64>(wrote) : -1;
    }

    return -1;
}

bool virtual_card_make_directory(const char* device_path)
{
    u32 slot = 0;
    const char* card_path = split_card_path(device_path, slot);
    if (card_path == nullptr)
    {
        return false;
    }

    ensure_lock();
    ScopedLock lock{ s_lock };
    VirtualMemoryCard* card = ready_card(slot);
    PathString host;
    if (card == nullptr || !host_path(*card, card_path, host))
    {
        return false;
    }

    if (find_entry(*card, card_path) < 0 && kMemoryCardDirectoryCost > free_bytes(*card))
    {
        return false;
    }

    if (!native_make_directory(host.c_str()))
    {
        return false;
    }

    return add_entry(*card, card_path, true) >= 0;
}

bool virtual_card_remove(const char* device_path, bool directory)
{
    u32 slot = 0;
    const char* card_path = split_card_path(device_path, slot);
    if (card_path == nullptr)
    {
        return false;
    }

    ensure_lock();
    ScopedLock lock{ s_lock };
    VirtualMemoryCard* card = ready_card(slot);
    PathString host;
    if (card == nullptr || !host_path(*card, card_path, host))
    {
        return false;
    }

    const bool removed = directory ? native_remove_directory(host.c_str()) : native_remove(host.c_str());
    const s32 entry = find_entry(*card, card_path);
    if (removed && entry >= 0)
    {
        drop_entry(*card, static_cast<u32>(entry));
    }
    return removed;
}

} // namespace detail
} // namespace ember::sys::fs
