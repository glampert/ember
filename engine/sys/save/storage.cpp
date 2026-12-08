// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: storage.cpp
// Brief: SaveStorage (engine/sys/save.hpp): requests from the main thread, run on the save thread
//        over fs (ReadFile/WriteFile on a card's or the file device's resolved paths).
//
// Derived from quake2-ps2: src/ps2/save/slot_archive.cpp (StoreSlot, RestoreSlot, ListSlots),
// memcard.cpp (EnsureSaveDir, the space check) and mc_icon.cpp (EnsureSaveIcons). Unlike quake2:
// asynchronous on a thread of its own, both card slots, and no in-place write unless asked.
//
// Threads: the main thread resolves every path (the mount table is its own), allocates what a
// request needs, fills the request and wakes the thread; the thread neither allocates nor logs,
// and signals when done; poll() collects the result, frees and logs. A write (one slot, two
// copies, A and B):
//   1. the card is still the one the Target names, and has room for the new copy (plus the folder
//      and icons on a first save) besides the slot's current copy;
//   2. the target copy (never the newest intact one) is deleted, written and closed: a failure
//      deletes it again, and the newest copy is untouched;
//   3. the older copy goes: the slot holds one copy at rest, two only while saving.
// ================================================================================================

#include "ember/engine/sys/save.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/compression/compression.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/save/slot_archive.hpp"
#include "ember/engine/time/time.hpp"

#include <cstring>

namespace ember::sys::save
{

using detail::ArchiveHeader;
using detail::CopyChoice;
using detail::CopyState;
using detail::HeaderCheck;
using detail::kArchiveHeaderBytes;
using fs::MemoryCardState;

namespace
{

constexpr u32 kStackBytes = 16 * 1024;
constexpr u32 kStagingBytes = 16 * 1024;
constexpr u32 kCopies = 2;

enum class Op : u8
{
    Scan,
    Query,
    Read,
    Write,
    Erase,
    Format,
    Quit,
};

const char* op_name(Op op)
{
    switch (op)
    {
    case Op::Scan: return "scan";
    case Op::Query: return "query";
    case Op::Read: return "read";
    case Op::Write: return "write";
    case Op::Erase: return "erase";
    case Op::Format: return "format";
    case Op::Quit: return "quit";
    }
    return "?";
}

bool valid_card_dir(const char* name)
{
    const usize length = std::strlen(name);
    if (length == 0 || length > kMaxCardDirChars)
    {
        return false;
    }

    for (const char* c = name; *c != '\0'; ++c)
    {
        const bool ok = (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_';
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

u32 kib(u32 bytes)
{
    return (bytes + 1023) / 1024;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// The request: what main hands the thread, and what the thread hands back.

struct SaveStorage::Request
{
    Op op = Op::Scan;
    Target target;
    Slot slot = Slot{ 0 };

    fs::ResolvedPath root; // the target's save folder, with a trailing separator
    bool root_ok = false;
    fs::ResolvedPath card_folders[fs::kMemoryCardPorts]; // scan: each card's game folder
    bool card_folder_ok[fs::kMemoryCardPorts] = {};

    // Write.
    std::span<const u8> data;
    FixedString<kMaxLabelChars + 1> label;
    u64 user_stamp = 0;
    bool allow_in_place = false;
    compression::Deflater deflater;
    mem::UniquePtr<u8[]> packed;
    u32 raw_crc = 0;

    // Read.
    std::span<u8> out;
    Array<u8>* out_array = nullptr;
    u32 read_bytes = 0;
    compression::Inflater inflater;

    // Format.
    u32 generation = 0;

    // Back from the thread.
    Result result = Result::None;
    u64 start_ticks = 0;
};

// ------------------------------------------------------------------------------------------------
// The save thread's side. No allocation, no logging: errors go to m_error for poll() to log.

struct StorageWorker
{
    SaveStorage& storage;
    SaveStorage::Request& request;

    std::span<u8> staging() { return { storage.m_staging.get(), kStagingBytes }; }

    Result fail(Result result, const char* message)
    {
        storage.m_error.assign(message);
        return result;
    }

    // The card still in the Target's slot, ready. Format asks for an Unformatted one instead.
    Result check_card(fs::MemoryCardInfo& info, MemoryCardState wanted = MemoryCardState::Ready)
    {
        if (storage.m_config.card_dir == nullptr)
        {
            return fail(Result::NoDevice, "This game does not save to memory cards.");
        }

        info = fs::probe_memory_card(request.target.port);
        if (info.state == wanted && info.generation == request.target.generation)
        {
            return Result::Ok;
        }

        storage.m_error.format("The memory card in MEMORY CARD slot %u: %s.",
                               fs::memory_card_index(request.target.port) + 1, fs::memory_card_state_name(info.state));
        switch (info.state)
        {
        case MemoryCardState::NoDriver: return Result::NoDriver;
        case MemoryCardState::NoCard: return Result::NoCard;
        case MemoryCardState::NotPs2Card: return Result::NotPs2Card;
        case MemoryCardState::Unformatted:
            return wanted == MemoryCardState::Unformatted ? Result::CardChanged : Result::Unformatted;
        case MemoryCardState::Error: return Result::CardError;
        case MemoryCardState::Ready:
            if (info.state == wanted)
            {
                storage.m_error.format("The memory card in MEMORY CARD slot %u was changed.",
                                       fs::memory_card_index(request.target.port) + 1);
                return Result::CardChanged;
            }
            return Result::CardError; // format asked for a card that is formatted
        }
        return Result::CardError;
    }

    // Before every slot operation: the device is there (and for a card, the same one).
    Result check_target(fs::MemoryCardInfo& info)
    {
        // A card's own state first: "no card" says more than "nowhere to save".
        if (request.target.kind == DeviceKind::MemoryCard)
        {
            const Result card = check_card(info);
            if (card != Result::Ok)
            {
                return card;
            }
        }

        if (!request.root_ok)
        {
            return fail(Result::NoDevice, "There is nowhere to save on this device.");
        }
        return Result::Ok;
    }

    bool child(const char* name, fs::ResolvedPath& out)
    {
        out = request.root;
        return out.path.append(name) && !out.path.truncated();
    }

    // The game folder itself: the root without its trailing separator.
    fs::ResolvedPath folder()
    {
        fs::ResolvedPath out = request.root;
        out.path.assign(request.root.path.view().substr(0, request.root.path.size() - 1));
        return out;
    }

    bool copy_path(Slot slot, u32 copy, fs::ResolvedPath& out)
    {
        FixedString<32> name;
        name.format("slot%02u_%c.sav", slot_index(slot), copy == 0 ? 'a' : 'b');
        return child(name.c_str(), out);
    }

    // A copy's header, and its file's size.
    CopyState load_copy(Slot slot, u32 copy, ArchiveHeader& header, u32& file_bytes)
    {
        CopyState state;
        file_bytes = 0;

        fs::ResolvedPath path;
        fs::ReadFile file;
        if (!copy_path(slot, copy, path) || !file.open(path))
        {
            return state;
        }

        state.present = true;
        file_bytes = file.size() > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(file.size());

        u8 bytes[kArchiveHeaderBytes];
        if (file.read(bytes, kArchiveHeaderBytes) != kArchiveHeaderBytes)
        {
            return state; // Damaged
        }

        state.check = detail::decode_header(std::span<const u8, kArchiveHeaderBytes>{ bytes }, file.size(),
                                            storage.m_config.game_version, header);
        state.sequence = header.sequence;
        return state;
    }

    // Both copies of a slot, and which to take and replace.
    CopyChoice load_slot(Slot slot, ArchiveHeader (&headers)[kCopies], u32 (&sizes)[kCopies],
                         CopyState (&states)[kCopies])
    {
        for (u32 copy = 0; copy < kCopies; ++copy)
        {
            states[copy] = load_copy(slot, copy, headers[copy], sizes[copy]);
        }
        return detail::choose_copies(states);
    }

    // ---- Scan ----

    Result scan()
    {
        for (u32 port = 0; port < fs::kMemoryCardPorts; ++port)
        {
            MemoryCardSlot& card = storage.m_cards[port];
            card.info = fs::probe_memory_card(static_cast<fs::MemoryCardPort>(port));
            card.has_saves = card.info.state == MemoryCardState::Ready && request.card_folder_ok[port] &&
                             fs::directory_exists(request.card_folders[port]);
        }

        storage.m_file_available = request.root_ok;
        return Result::Ok;
    }

    // ---- Query ----

    Result query()
    {
        for (u32 i = 0; i < storage.m_config.slot_count; ++i)
        {
            storage.m_slots[i] = SlotInfo{};
            storage.m_slots[i].slot = Slot{ i };
        }

        fs::MemoryCardInfo info;
        const Result target = check_target(info);
        if (target != Result::Ok)
        {
            return target;
        }

        for (u32 i = 0; i < storage.m_config.slot_count; ++i)
        {
            ArchiveHeader headers[kCopies];
            u32 sizes[kCopies];
            CopyState states[kCopies];
            const CopyChoice choice = load_slot(Slot{ i }, headers, sizes, states);

            SlotInfo& slot = storage.m_slots[i];
            slot.state = choice.state;
            if (choice.newest >= 0)
            {
                const ArchiveHeader& newest = headers[choice.newest];
                slot.bytes = newest.raw_bytes;
                slot.sequence = newest.sequence;
                slot.user_stamp = newest.user_stamp;
                slot.label.assign(newest.label.view());
            }
        }
        return Result::Ok;
    }

    // ---- Read ----

    // One copy's payload into the request's output, every CRC checked.
    bool read_copy(Slot slot, u32 copy)
    {
        fs::ResolvedPath path;
        fs::ReadFile file;
        if (!copy_path(slot, copy, path) || !file.open(path))
        {
            return false;
        }

        u8 bytes[kArchiveHeaderBytes];
        ArchiveHeader header;
        if (file.read(bytes, kArchiveHeaderBytes) != kArchiveHeaderBytes ||
            detail::decode_header(std::span<const u8, kArchiveHeaderBytes>{ bytes }, file.size(),
                                  storage.m_config.game_version, header) != HeaderCheck::Valid ||
            header.raw_bytes > request.out.size())
        {
            return false;
        }

        const std::span<u8> out = request.out.first(header.raw_bytes);
        u32 packed_crc = 0;
        if (!header.deflated)
        {
            if (file.read(out.data(), header.packed_bytes) != header.packed_bytes)
            {
                return false;
            }
            packed_crc = compression::crc32(0, out);
        }
        else
        {
            request.inflater.begin(out);
            u32 left = header.packed_bytes;
            compression::InflateStatus status = compression::InflateStatus::NeedsInput;
            while (left > 0 && status == compression::InflateStatus::NeedsInput)
            {
                const u32 chunk = left < kStagingBytes ? left : kStagingBytes;
                if (file.read(staging().data(), chunk) != chunk)
                {
                    return false;
                }

                packed_crc = compression::crc32(packed_crc, staging().first(chunk));
                left -= chunk;
                status = request.inflater.feed(staging().first(chunk), left == 0);
            }

            if (status != compression::InflateStatus::Done || left != 0)
            {
                return false;
            }
        }

        if (packed_crc != header.packed_crc || compression::crc32(0, out) != header.raw_crc)
        {
            return false;
        }

        request.read_bytes = header.raw_bytes;
        return true;
    }

    Result read()
    {
        fs::MemoryCardInfo info;
        const Result target = check_target(info);
        if (target != Result::Ok)
        {
            return target;
        }

        ArchiveHeader headers[kCopies];
        u32 sizes[kCopies];
        CopyState states[kCopies];
        const CopyChoice choice = load_slot(request.slot, headers, sizes, states);

        switch (choice.state)
        {
        case SlotState::Empty: return fail(Result::Empty, "There is no saved game in that slot.");
        case SlotState::Corrupt: return fail(Result::Corrupt, "The save game is damaged.");
        case SlotState::Incompatible:
            return fail(Result::Incompatible, "This save was made by a different version of the game.");
        case SlotState::Valid: break;
        }

        if (read_copy(request.slot, static_cast<u32>(choice.newest)))
        {
            return Result::Ok;
        }

        // The newest header was intact but its payload was not: the slot's older copy, if any.
        if (choice.fallback >= 0 && read_copy(request.slot, static_cast<u32>(choice.fallback)))
        {
            storage.m_recovered_older = true;
            return Result::Ok;
        }

        return fail(Result::Corrupt, "The save game is damaged.");
    }

    // ---- Write ----

    // A file on the card that should hold `bytes`: rewritten only when it differs.
    bool write_if_different(const char* name, std::span<const u8> bytes)
    {
        fs::ResolvedPath path;
        if (!child(name, path))
        {
            return false;
        }

        {
            fs::ReadFile existing;
            if (existing.open(path) && existing.size() == bytes.size())
            {
                bool same = true;
                for (u32 offset = 0; same && offset < bytes.size(); offset += kStagingBytes)
                {
                    const u32 left = static_cast<u32>(bytes.size()) - offset;
                    const u32 chunk = left < kStagingBytes ? left : kStagingBytes;
                    same = existing.read(staging().data(), chunk) == chunk &&
                           std::memcmp(staging().data(), bytes.data() + offset, chunk) == 0;
                }
                if (same)
                {
                    return true;
                }
            }
        }

        fs::WriteFile file;
        const bool wrote = file.open(path, fs::WriteMode::Truncate) &&
                           file.write(bytes.data(), static_cast<u32>(bytes.size())) == bytes.size();
        const bool closed = file.close();
        ++storage.m_stats.icon_writes;
        return wrote && closed;
    }

    // The card's game folder with current icons: once per card (generation) a run.
    bool prepare_card_folder(const fs::MemoryCardInfo& info)
    {
        const u32 port = fs::memory_card_index(info.port);
        if (storage.m_icons_checked[port] == info.generation + 1)
        {
            return true;
        }

        const fs::ResolvedPath game_folder = folder();
        if (!fs::directory_exists(game_folder) && !fs::make_directory(game_folder))
        {
            return false;
        }

        // The model first, then icon.sys, which names it: a browser never sees a dangling name.
        if (!write_if_different(kIconName, { storage.m_icon.data(), storage.m_icon.size() }) ||
            !write_if_different(kIconSysName, { storage.m_icon_sys.data(), storage.m_icon_sys.size() }))
        {
            return false;
        }

        storage.m_icons_checked[port] = info.generation + 1;
        return true;
    }

    Result write()
    {
        fs::MemoryCardInfo info;
        const Result target = check_target(info);
        if (target != Result::Ok)
        {
            return target;
        }

        ArchiveHeader headers[kCopies];
        u32 sizes[kCopies];
        CopyState states[kCopies];
        const CopyChoice choice = load_slot(request.slot, headers, sizes, states);
        const u32 replace = choice.write_target;
        const u32 other = replace == 0 ? 1u : 0u;

        // Deflate, unless that would not shrink it: then the raw bytes are the payload.
        const std::span<const u8> data = request.data;
        const s64 packed = data.empty() ? -1 : request.deflater.deflate(data, { request.packed.get(), data.size() });
        const bool deflated = packed > 0 && static_cast<u64>(packed) < data.size();
        const std::span<const u8> payload =
            deflated ? std::span<const u8>{ request.packed.get(), static_cast<usize>(packed) } : data;

        ArchiveHeader header;
        header.sequence = choice.next_sequence;
        header.game_version = storage.m_config.game_version;
        header.deflated = deflated;
        header.raw_bytes = static_cast<u32>(data.size());
        header.raw_crc = compression::crc32(0, data);
        header.packed_bytes = static_cast<u32>(payload.size());
        header.packed_crc = compression::crc32(0, payload);
        header.user_stamp = request.user_stamp;
        header.label.assign(request.label.view());
        request.raw_crc = header.raw_crc;

        u8 header_bytes[kArchiveHeaderBytes];
        detail::encode_header(header, std::span<u8, kArchiveHeaderBytes>{ header_bytes });
        const u32 file_bytes = kArchiveHeaderBytes + header.packed_bytes;

        bool in_place = false;
        if (request.target.kind == DeviceKind::MemoryCard)
        {
            // Room for the new copy beside the newest one; the copy it replaces gives its space back.
            u32 needed = fs::memory_card_file_cost(file_bytes);
            if (!fs::directory_exists(folder()))
            {
                needed += fs::kMemoryCardDirectoryCost + fs::memory_card_file_cost(storage.m_icon.size()) +
                          fs::memory_card_file_cost(storage.m_icon_sys.size());
            }

            u32 available = info.free_bytes;
            if (states[replace].present)
            {
                available += fs::memory_card_file_cost(sizes[replace]);
            }

            if (needed > available)
            {
                const u32 with_other = states[other].present ? available + fs::memory_card_file_cost(sizes[other]) : 0;
                if (!request.allow_in_place || with_other < needed)
                {
                    storage.m_space = { needed, available };
                    storage.m_error.format("Not enough free space on the memory card: %u KB needed, %u KB free.",
                                           kib(needed), kib(available));
                    return Result::NoSpace;
                }
                in_place = true;
            }

            if (!prepare_card_folder(info))
            {
                return fail(Result::WriteFailed, "Could not write the save icon to the memory card.");
            }
        }

        fs::ResolvedPath replace_path;
        fs::ResolvedPath other_path;
        if (!copy_path(request.slot, replace, replace_path) || !copy_path(request.slot, other, other_path))
        {
            return fail(Result::WriteFailed, "The save folder's path is too long.");
        }

        if (in_place && states[other].present && !fs::remove(other_path))
        {
            return fail(Result::WriteFailed, "Could not replace the old save.");
        }
        if (states[replace].present && !fs::remove(replace_path))
        {
            return fail(Result::WriteFailed, "Could not replace the old save.");
        }

        fs::WriteFile file;
        const bool wrote = file.open(replace_path, fs::WriteMode::Truncate) &&
                           file.write(header_bytes, kArchiveHeaderBytes) == kArchiveHeaderBytes &&
                           file.write(payload.data(), header.packed_bytes) == header.packed_bytes;
        const bool closed = file.close();
        if (!wrote || !closed)
        {
            fs::remove(replace_path); // best effort: a partial copy reads as damaged anyway
            return fail(Result::WriteFailed, in_place ? "Could not write the save; the previous save was replaced."
                                                      : "Could not write the save; the previous save is kept.");
        }

        // The new copy is whole: the old one goes (a failure leaves two, and the newer wins).
        if (!in_place && states[other].present)
        {
            fs::remove(other_path);
        }
        return Result::Ok;
    }

    // ---- Erase, format ----

    Result erase()
    {
        fs::MemoryCardInfo info;
        const Result target = check_target(info);
        if (target != Result::Ok)
        {
            return target;
        }

        for (u32 copy = 0; copy < kCopies; ++copy)
        {
            fs::ResolvedPath path;
            if (copy_path(request.slot, copy, path) && fs::exists(path) && !fs::remove(path))
            {
                return fail(Result::WriteFailed, "Could not delete the save.");
            }
        }
        return Result::Ok;
    }

    Result format()
    {
        fs::MemoryCardInfo info;
        const Result check = check_card(info, MemoryCardState::Unformatted);
        if (check != Result::Ok)
        {
            return check;
        }

        if (!fs::format_memory_card(request.target.port, request.target.generation))
        {
            return fail(Result::CardError, "Could not format the memory card.");
        }
        return Result::Ok;
    }

    Result run()
    {
        switch (request.op)
        {
        case Op::Scan: return scan();
        case Op::Query: return query();
        case Op::Read: return read();
        case Op::Write: return write();
        case Op::Erase: return erase();
        case Op::Format: return format();
        case Op::Quit: break;
        }
        return Result::None;
    }
};

// ------------------------------------------------------------------------------------------------
// SaveStorage: the main thread's side

SaveStorage::SaveStorage() = default;

SaveStorage::~SaveStorage()
{
    shutdown();
}

EMBER_COLD_FN bool SaveStorage::init(const StorageConfig& config)
{
    EMBER_VERIFY_MSG(!m_initialized, "SaveStorage initialized twice");

    if (config.slot_count == 0 || config.slot_count > kMaxSlots || config.max_save_bytes == 0)
    {
        log::error(log::Channel::Sys, "save: %u slots of %u bytes: 1 to %u slots of at least a byte", config.slot_count,
                   config.max_save_bytes, kMaxSlots);
        return false;
    }

    if (config.card_dir != nullptr && !valid_card_dir(config.card_dir))
    {
        log::error(log::Channel::Sys, "save: card folder \"%s\": at most %u of A-Z, 0-9, '-' and '_'", config.card_dir,
                   kMaxCardDirChars);
        return false;
    }

    if (config.file_root != nullptr && !fs::is_valid_path(config.file_root))
    {
        log::error(log::Channel::Sys, "save: file root \"%s\" is not an engine path", config.file_root);
        return false;
    }

    u8 icon_sys[kIconSysBytes];
    if (config.card_dir != nullptr && !encode_icon_sys(config.icon_style, icon_sys))
    {
        log::error(log::Channel::Sys, "save: the icon title (\"%s\", \"%s\") is too long or not plain ASCII",
                   config.icon_style.title_line1, config.icon_style.title_line2);
        return false;
    }

    m_config = config;
    m_result = Result::None;
    m_initialized = true;
    for (u32 i = 0; i < fs::kMemoryCardPorts; ++i)
    {
        m_cards[i] = MemoryCardSlot{};
        m_cards[i].info.port = static_cast<fs::MemoryCardPort>(i);
        m_icons_checked[i] = 0;
    }
    return true;
}

EMBER_COLD_FN void SaveStorage::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    if (m_thread_running)
    {
        if (m_result == Result::Pending)
        {
            m_done.wait();
            finish();
        }

        m_request->op = Op::Quit;
        m_wake.signal();
        m_thread.join();
        m_thread_running = false;
    }

    // Also what a thread that did not start left behind.
    m_wake.shutdown();
    m_done.shutdown();
    m_request.reset();
    m_staging.reset();
    m_stack.reset();

    m_icon.shutdown();
    m_icon_sys.shutdown();
    m_initialized = false;
}

bool SaveStorage::ensure_thread()
{
    if (m_thread_running)
    {
        return true;
    }

    if (m_request == nullptr)
    {
        m_request = mem::make_unique<Request>(mem::Tag::Save);
        m_staging = mem::make_unique<u8[]>(mem::Tag::Save, kStagingBytes, mem::Alignment::Align64);
        m_stack = mem::make_unique<u8[]>(mem::Tag::Save, kStackBytes, mem::Alignment::Align16);
    }

    if ((!m_request->inflater.initialized() && !m_request->inflater.init(mem::Tag::Save)) ||
        (!m_wake.valid() && !m_wake.init(0, 1, "save wake")) || (!m_done.valid() && !m_done.init(0, 1, "save done")))
    {
        return false;
    }

    const ThreadDesc<SaveStorage> desc{ "save",
                                        &SaveStorage::thread_main,
                                        *this,
                                        { m_stack.get(), kStackBytes },
                                        ThreadPriority::Save };
    if (!m_thread.start(desc))
    {
        return false;
    }

    m_thread_running = true;
    m_stats.thread_started = true;
    return true;
}

void SaveStorage::thread_main(SaveStorage& self)
{
    for (;;)
    {
        self.m_wake.wait();
        Request& request = *self.m_request;
        if (request.op == Op::Quit)
        {
            return;
        }

        StorageWorker worker{ self, request };
        request.result = worker.run();
        self.m_done.signal();
    }
}

bool SaveStorage::ready_to_start()
{
    EMBER_ASSERT_MSG(m_initialized, "SaveStorage used before init");
    if (!m_initialized || busy())
    {
        return false;
    }

    if (!ensure_thread())
    {
        m_result = Result::OutOfMemory;
        return false;
    }

    // What the last operation left: the request's buffers and its messages.
    Request& request = *m_request;
    request.deflater.shutdown();
    request.packed.reset();
    request.out = {};
    request.out_array = nullptr;
    request.read_bytes = 0;
    request.root_ok = false;
    m_error.clear();
    m_recovered_older = false;
    m_space = {};
    return true;
}

bool SaveStorage::resolve_target(const Target& target, fs::ResolvedPath& root)
{
    fs::PathString path;
    if (target.kind == DeviceKind::MemoryCard)
    {
        if (m_config.card_dir == nullptr)
        {
            return false;
        }
        path.format("%s%s/", fs::memory_card_prefix(target.port), m_config.card_dir);
    }
    else
    {
        if (m_config.file_root == nullptr)
        {
            return false;
        }
        path.assign(m_config.file_root);
        if (!path.empty() && path.view().back() != '/')
        {
            path.append('/');
        }
    }

    return !path.truncated() && fs::resolve(path.c_str(), root);
}

bool SaveStorage::build_icons()
{
    if (!m_icon.empty())
    {
        return true;
    }

    if (!m_icon_sys.is_initialized() && !m_icon_sys.init(kIconSysBytes, mem::Tag::Save))
    {
        return false;
    }
    m_icon_sys.resize(kIconSysBytes);
    if (!encode_icon_sys(m_config.icon_style, std::span<u8, kIconSysBytes>{ m_icon_sys.data(), kIconSysBytes }))
    {
        return false;
    }

    const IconGenerator default_icon;
    ++m_stats.icon_builds;
    return encode_icon(m_config.icon != nullptr ? *m_config.icon : default_icon, mem::Tag::Save, m_icon);
}

void SaveStorage::wake()
{
    m_request->start_ticks = time::now();
    m_request->result = Result::Pending;
    m_result = Result::Pending;
    ++m_stats.operations;
    m_wake.signal();
}

bool SaveStorage::begin_scan()
{
    if (!ready_to_start())
    {
        return false;
    }

    Request& request = *m_request;
    request.op = Op::Scan;
    for (u32 port = 0; port < fs::kMemoryCardPorts; ++port)
    {
        const Target card{ DeviceKind::MemoryCard, static_cast<fs::MemoryCardPort>(port), 0 };
        fs::ResolvedPath root;
        request.card_folder_ok[port] = resolve_target(card, root);
        if (request.card_folder_ok[port])
        {
            request.card_folders[port] = root;
            request.card_folders[port].path.assign(root.path.view().substr(0, root.path.size() - 1));
        }
    }
    request.root_ok = resolve_target(Target::file(), request.root) && fs::initialized();
    wake();
    return true;
}

bool SaveStorage::begin_query(const Target& target)
{
    if (!ready_to_start())
    {
        return false;
    }

    Request& request = *m_request;
    request.op = Op::Query;
    request.target = target;
    request.root_ok = resolve_target(target, request.root);
    wake();
    return true;
}

bool SaveStorage::begin_read(const Target& target, Slot slot, Array<u8>& out)
{
    EMBER_ASSERT_MSG(slot_index(slot) < m_config.slot_count, "save slot %u of %u", slot_index(slot),
                     m_config.slot_count);
    EMBER_ASSERT_MSG(out.is_initialized() && out.capacity() >= m_config.max_save_bytes,
                     "save read into %u bytes, max_save_bytes is %u", out.capacity(), m_config.max_save_bytes);

    if (slot_index(slot) >= m_config.slot_count || !out.is_initialized() || out.capacity() < m_config.max_save_bytes ||
        !ready_to_start())
    {
        return false;
    }

    Request& request = *m_request;
    request.op = Op::Read;
    request.target = target;
    request.slot = slot;
    request.root_ok = resolve_target(target, request.root);
    out.resize(out.capacity());
    request.out = { out.data(), out.size() };
    request.out_array = &out;
    wake();
    return true;
}

bool SaveStorage::begin_write(const Target& target, Slot slot, std::span<const u8> data, const char* label,
                              u64 user_stamp, bool allow_in_place)
{
    EMBER_ASSERT_MSG(slot_index(slot) < m_config.slot_count, "save slot %u of %u", slot_index(slot),
                     m_config.slot_count);

    if (slot_index(slot) >= m_config.slot_count || !ready_to_start())
    {
        return false;
    }

    if (data.size() > m_config.max_save_bytes)
    {
        m_result = Result::TooLarge;
        m_error.format("The save is %zu bytes; at most %u fit.", data.size(), m_config.max_save_bytes);
        return false;
    }

    Request& request = *m_request;
    if (target.kind == DeviceKind::MemoryCard && m_config.card_dir != nullptr && !build_icons())
    {
        m_result = Result::OutOfMemory;
        m_error.assign("Not enough memory, or a malformed icon, for the save icon.");
        return false;
    }

    // The deflate state and an output no bigger than the input (else the save is stored as is).
    request.packed = mem::UniquePtr<u8[]>{ static_cast<u8*>(
        mem::try_alloc(data.size() > 0 ? data.size() : 1, mem::Tag::Save, mem::Alignment::Align16)) };
    if (request.packed == nullptr || !request.deflater.init(mem::Tag::Save))
    {
        request.packed.reset();
        m_result = Result::OutOfMemory;
        m_error.assign("Not enough memory to save.");
        return false;
    }

    request.op = Op::Write;
    request.target = target;
    request.slot = slot;
    request.root_ok = resolve_target(target, request.root);
    request.data = data;
    request.label.assign(label != nullptr ? label : "");
    request.user_stamp = user_stamp;
    request.allow_in_place = allow_in_place;
#if EMBER_ENABLE_ASSERTS
    request.raw_crc = compression::crc32(0, data); // checked again at poll(): the data must not change meanwhile
#endif

    wake();
    return true;
}

bool SaveStorage::begin_erase(const Target& target, Slot slot)
{
    EMBER_ASSERT_MSG(slot_index(slot) < m_config.slot_count, "save slot %u of %u", slot_index(slot),
                     m_config.slot_count);

    if (slot_index(slot) >= m_config.slot_count || !ready_to_start())
    {
        return false;
    }

    Request& request = *m_request;
    request.op = Op::Erase;
    request.target = target;
    request.slot = slot;
    request.root_ok = resolve_target(target, request.root);
    wake();
    return true;
}

bool SaveStorage::begin_format(fs::MemoryCardPort port, u32 generation)
{
    if (!ready_to_start())
    {
        return false;
    }

    Request& request = *m_request;
    request.op = Op::Format;
    request.target = Target{ DeviceKind::MemoryCard, port, generation };
    request.root_ok = true;
    wake();
    return true;
}

Result SaveStorage::poll()
{
    if (m_result == Result::Pending && m_done.try_wait())
    {
        finish();
    }
    return m_result;
}

void SaveStorage::finish()
{
    Request& request = *m_request;
    m_result = request.result;

    if (request.op == Op::Read && request.out_array != nullptr)
    {
        request.out_array->resize(m_result == Result::Ok ? request.read_bytes : 0);
        request.out_array = nullptr;
        request.out = {};
    }

    if (request.op == Op::Write)
    {
#if EMBER_ENABLE_ASSERTS
        const u32 crc_now = compression::crc32(0, request.data);
        EMBER_ASSERT_MSG(m_result != Result::Ok || crc_now == request.raw_crc,
                         "save data changed while it was being written");
#endif // EMBER_ENABLE_ASSERTS

        request.deflater.shutdown();
        request.packed.reset();
        request.data = {};
    }

    const u32 ms = static_cast<u32>(time::ticks_to_ms(time::now() - request.start_ticks));
    FixedString<48> where;
    if (request.op == Op::Scan)
    {
        where.assign("both card slots and the file device");
    }
    else if (request.target.kind == DeviceKind::MemoryCard)
    {
        where.format("memory card %u", fs::memory_card_index(request.target.port) + 1);
    }
    else
    {
        where.assign("file");
    }

    if (m_result == Result::Ok)
    {
        log::info(log::Channel::Sys, "save: %s (%s): ok in %u ms%s", op_name(request.op), where.c_str(), ms,
                  m_recovered_older ? " (the newest copy was damaged: read the older one)" : "");
    }
    else
    {
        log::warning(log::Channel::Sys, "save: %s (%s): %s in %u ms: %s", op_name(request.op), where.c_str(),
                     result_name(m_result), ms, m_error.c_str());
    }
}

EMBER_COLD_FN const char* result_name(Result result)
{
    switch (result)
    {
    case Result::None: return "none";
    case Result::Pending: return "pending";
    case Result::Ok: return "ok";
    case Result::Empty: return "empty";
    case Result::Corrupt: return "corrupt";
    case Result::Incompatible: return "incompatible";
    case Result::NoDevice: return "no device";
    case Result::NoDriver: return "no driver";
    case Result::NoCard: return "no card";
    case Result::NotPs2Card: return "not a PS2 card";
    case Result::Unformatted: return "unformatted";
    case Result::CardError: return "card error";
    case Result::CardChanged: return "card changed";
    case Result::NoSpace: return "no space";
    case Result::TooLarge: return "too large";
    case Result::WriteFailed: return "write failed";
    case Result::ReadFailed: return "read failed";
    case Result::OutOfMemory: return "out of memory";
    }
    return "?";
}

} // namespace ember::sys::save
