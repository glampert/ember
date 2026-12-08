// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: save.hpp
// Brief: Save storage (system.md §4, D-49): numbered save slots on a memory card (either MEMORY
//        CARD slot, the player's choice) or in a folder (PC, or a PS2 booted from host:, USB or
//        HDD), each slot checked by CRC and stamped with the game's version, written so that a
//        failed save never loses the previous one.
//
// Asynchronous: every operation starts with begin_*() and runs on a low-priority save thread (a
// card save takes a second or two), while the game keeps drawing frames and polls() for the
// result. One operation at a time. The thread and its buffers are created by the first request,
// so a game that never saves pays nothing for SaveStorage.
//
//   save.begin_scan(); // which cards are in, and do they hold this game's saves
//   ... poll() until it is not Pending; memory_cards() lists both slots; let the player choose
//   save.begin_write(target, Slot{ 0 }, bytes, "Level 3, 2h 10m");
//   ... show "Saving. Do not remove the memory card." while busy(), then poll() for the result
//
// A card operation first checks that the card is still the one its Target names (its slot's
// generation from the scan): a swapped card is CardChanged and nothing is written. The game shows
// any notice ("do not remove the memory card") while busy(); last_error() is for the player.
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/memory_card.hpp"
#include "ember/engine/sys/save/icon.hpp"
#include "ember/engine/sys/thread.hpp"

#include <span>

namespace ember::sys::save
{

constexpr u32 kMaxSlots = 16;
constexpr u32 kMaxCardDirChars = 31; // a memory card folder name
constexpr u32 kMaxLabelChars = 31;

// A save slot: Slot{ n } with n below StorageConfig::slot_count.
enum class Slot : u32
{
};

constexpr u32 slot_index(Slot slot)
{
    return static_cast<u32>(slot);
}

enum class DeviceKind : u8
{
    MemoryCard,
    File,
};

// Where an operation goes. For a card: the slot and its generation from the last scan.
struct Target
{
    DeviceKind kind = DeviceKind::File;
    fs::MemoryCardPort port = fs::MemoryCardPort::Port0;
    u32 generation = 0;

    static Target file() { return Target{}; }
    static Target card(const fs::MemoryCardInfo& info)
    {
        return Target{ DeviceKind::MemoryCard, info.port, info.generation };
    }
};

enum class Result : u8
{
    None,    // nothing asked yet
    Pending, // the save thread is on it
    Ok,
    Empty,        // read: nothing saved in that slot
    Corrupt,      // read: copies exist but none is intact
    Incompatible, // read: saved by another version of the game (StorageConfig::game_version)
    NoDevice,     // no card folder or file root configured, or user/ is not mounted (a disc boot)
    NoDriver,     // the card drivers are not running
    NoCard,
    NotPs2Card,
    Unformatted, // begin_format() makes it usable
    CardError,
    CardChanged, // the card in the slot is not the one the Target names: scan again
    NoSpace,     // space() says how much more is needed
    TooLarge,    // more than StorageConfig::max_save_bytes
    WriteFailed, // the previous save in the slot is still there
    ReadFailed,
    OutOfMemory,
};

const char* result_name(Result result);

enum class SlotState : u8
{
    Empty,
    Valid,
    Corrupt,
    Incompatible,
};

struct StorageConfig
{
    // The memory card folder for this game ("EMBER-TPG"): upper-case letters, digits, '-' and
    // '_', at most kMaxCardDirChars. Null: no card saves.
    const char* card_dir = nullptr;

    // An engine path to the save folder on the file device ("user/save/"). Null: no file saves.
    const char* file_root = nullptr;

    // What the PS2's browser shows for the card folder. icon null: the default square.
    IconStyle icon_style;
    const IconGenerator* icon = nullptr;

    // Saves written by another game_version read as Incompatible.
    u32 game_version = 0;
    u32 slot_count = 4;         // 1..kMaxSlots
    u32 max_save_bytes = 65536; // the largest save, raw
};

struct MemoryCardSlot
{
    fs::MemoryCardInfo info;
    bool has_saves = false; // the card holds this game's folder
};

struct SlotInfo
{
    Slot slot = Slot{ 0 };
    SlotState state = SlotState::Empty;
    u32 bytes = 0;    // the save's raw size
    u32 sequence = 0; // grows with every save to the slot
    u64 user_stamp = 0;
    FixedString<kMaxLabelChars + 1> label;
};

struct SpaceInfo
{
    u32 needed_bytes = 0; // what the last card write needed
    u32 free_bytes = 0;   // what the card had for it
};

class SaveStorage final
{
public:
    SaveStorage();
    ~SaveStorage();

    SaveStorage(const SaveStorage&) = delete;
    SaveStorage& operator=(const SaveStorage&) = delete;

    // Checks the configuration; allocates and starts nothing. The strings must outlive the storage.
    bool init(const StorageConfig& config);

    // Waits for the operation in flight, stops the thread and frees everything.
    void shutdown();
    bool initialized() const { return m_initialized; }

    // Each returns false, starting nothing, while busy or for a bad argument; poll() then says
    // why when it is not Pending (TooLarge, OutOfMemory). Otherwise poll() is Pending until done.

    // Both card slots (memory_cards()) and whether the file device is usable (file_available()).
    bool begin_scan();

    // Every slot's state on the target (slots()).
    bool begin_query(const Target& target);

    // The newest intact copy, into out: initialized with at least max_save_bytes of capacity,
    // left alone until poll() is no longer Pending, then sized to the save.
    bool begin_read(const Target& target, Slot slot, Array<u8>& out);

    // data stays the caller's and unchanged until poll() is no longer Pending. Without
    // allow_in_place, a card with no room for a second copy fails with NoSpace; with it, the old
    // copy goes first, so a failure then loses the slot's previous save.
    bool begin_write(const Target& target, Slot slot, std::span<const u8> data, const char* label, u64 user_stamp = 0,
                     bool allow_in_place = false);

    bool begin_erase(const Target& target, Slot slot);

    // An Unformatted card only, the one from the scan (its generation).
    bool begin_format(fs::MemoryCardPort port, u32 generation);

    bool busy() const { return m_result == Result::Pending; }

    // Pending while the thread works; then the operation's result, until the next begin_*().
    Result poll();

    std::span<const MemoryCardSlot> memory_cards() const { return m_cards; }
    bool file_available() const { return m_file_available; }
    std::span<const SlotInfo> slots() const { return { m_slots, m_config.slot_count }; }
    SpaceInfo space() const { return m_space; }
    bool recovered_older() const { return m_recovered_older; } // the last read took the older copy
    const char* last_error() const { return m_error.c_str(); }

    // Tests: what the save thread did.
    struct Stats
    {
        bool thread_started = false;
        u32 icon_writes = 0; // icon files written to cards
        u32 icon_builds = 0; // IconGenerator runs
        u32 operations = 0;
    };
    const Stats& stats() const { return m_stats; }

    struct Request; // storage.cpp

private:
    friend struct StorageWorker; // storage.cpp: the save thread's side

    bool ready_to_start();
    bool ensure_thread();
    bool resolve_target(const Target& target, fs::ResolvedPath& root);
    bool build_icons();
    void wake();
    void finish();
    static void thread_main(SaveStorage& self);

    StorageConfig m_config;
    bool m_initialized = false;

    // Main thread: the request, written before the thread is woken.
    Result m_result = Result::None;
    mem::UniquePtr<Request> m_request;

    // The thread and its buffers, made by the first request.
    Thread m_thread;
    Semaphore m_wake;
    Semaphore m_done;
    mem::UniquePtr<u8[]> m_stack;
    mem::UniquePtr<u8[]> m_staging; // file reads and comparisons, 64-byte aligned for the card
    bool m_thread_running = false;

    // The icon files, built on the first card write.
    Array<u8> m_icon_sys;
    Array<u8> m_icon;

    // Results, written by the thread and read by the game once poll() is not Pending.
    MemoryCardSlot m_cards[fs::kMemoryCardPorts];
    bool m_file_available = false;
    SlotInfo m_slots[kMaxSlots];
    SpaceInfo m_space;
    bool m_recovered_older = false;
    FixedString<128> m_error;
    u32 m_icons_checked[fs::kMemoryCardPorts] = {}; // generation + 1 whose card has current icons
    Stats m_stats;
};

} // namespace ember::sys::save
