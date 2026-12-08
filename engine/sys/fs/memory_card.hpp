// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card.hpp
// Brief: fs's memory card device (system.md §3.5): which cards are in the console's two MEMORY
//        CARD slots, their state and free space, and formatting a blank one. Files on a card go
//        through ReadFile/WriteFile under mc0/ and mc1/ (mounted by start_memory_cards()); saves
//        go through sys::save::SaveStorage (engine/sys/save.hpp).
//
// PS2: libmc over the boot ROM's MCMAN/MCSERV (engine/ps2/sys/fs/memory_card.cpp). PC: no cards,
// unless a test installs virtual ones (detail::install_virtual_memory_card), so the card paths run
// under ASan too.
//
// Every call here is blocking (one or more IOP round trips on the PS2: milliseconds, seconds for
// a format) and may come from any thread: one lock serializes the card commands. A game that
// saves asynchronously leaves the card to SaveStorage's thread and asks it to scan instead.
// ================================================================================================
#pragma once

#include "ember/engine/sys/fs.hpp"

namespace ember::sys::fs
{

// The console's MEMORY CARD slots 1 and 2. (libmc calls them ports; its own "slot" argument is the
// multitap position, which is always 0: the ROM's MCMAN has no multitap.)
enum class MemoryCardPort : u8
{
    Port0, // MEMORY CARD slot 1
    Port1, // MEMORY CARD slot 2
};

constexpr u32 kMemoryCardPorts = 2;
constexpr u32 kMemoryCardClusterBytes = 1024;

enum class MemoryCardState : u8
{
    NoDriver,    // start_memory_cards() was not called, or the card drivers did not start
    NoCard,      // nothing in the slot
    NotPs2Card,  // a PS1 card or a PDA
    Unformatted, // a PS2 card with no file system: format_memory_card() makes it usable
    Error,       // the card answered but its state did not settle (pulled while probed, a failing card)
    Ready,
};

struct MemoryCardInfo
{
    MemoryCardPort port = MemoryCardPort::Port0;
    MemoryCardState state = MemoryCardState::NoDriver;
    u32 free_bytes = 0; // Ready only: whole free clusters
    // Changes whenever the slot's card may have changed (inserted, pulled, swapped, formatted).
    // An operation that needs "the same card the player chose" compares it.
    u32 generation = 0;
    s32 last_result = 0; // libmc's last answer, for logs
};

constexpr u32 memory_card_index(MemoryCardPort port)
{
    return static_cast<u32>(port);
}

// Once, after fs::init in the boot sequence (game::Config::memory_cards): starts the ROM's
// SIO2MAN, MCMAN and MCSERV and libmc (mcInit binds forever without MCSERV, and must not run
// late: iop.md). Mounts mc0/ and mc1/. False when the drivers did not start: every card then
// reports NoDriver. PC: mounts nothing and returns true.
bool start_memory_cards();
bool memory_cards_started();

// Asks the slot what it holds: one to four card commands.
MemoryCardInfo probe_memory_card(MemoryCardPort port);

// Formats an Unformatted card. Refused (false, nothing done) for any other state, or when the
// slot's generation is not `generation` (the card was swapped since the caller looked). Seconds.
bool format_memory_card(MemoryCardPort port, u32 generation);

// Blocks until no card has been written for kMemoryCardSettleMs, so a run can end. PCSX2 counts a
// card busy for 300 vsyncs after its last write or erase (MemcardBusy, 5 s NTSC, 6 s PAL) and
// asks before shutting down meanwhile, warning of corruption; a batch run cannot answer. A
// console needs no wait (mcClose returns once MCMAN committed the file), but exits are rare, so
// game::run and the test runner always settle. Returns at once when nothing was written.
constexpr u32 kMemoryCardSettleMs = 6'500;
void settle_memory_cards();

// What a file of `bytes` takes on a card: its whole clusters plus one for its directory entry.
u32 memory_card_file_cost(u32 bytes);

// What a new folder takes: its own first cluster and one for its entry in the parent. (A blank
// card formatted in PCSX2 had 8000 KiB free; a folder holding one small file left 7996.)
constexpr u32 kMemoryCardDirectoryCost = 2 * kMemoryCardClusterBytes;

const char* memory_card_state_name(MemoryCardState state);
const char* memory_card_root(MemoryCardPort port);   // device root: "mc0:/", "mc1:/"
const char* memory_card_prefix(MemoryCardPort port); // mount prefix: "mc0/", "mc1/"

namespace detail
{

#if EMBER_PLATFORM_PC
// Tests only (PC): a card in a slot, backed by a folder. The test owns it, so a pulled card keeps
// its files for a later install. Free space is capacity_bytes minus what the card's files and
// folders cost (memory_card_file_cost, kMemoryCardDirectoryCost); a write past it fails as on a
// full card. Only Ready cards hold files; formatting an Unformatted card removes every file and
// folder it recorded.
struct VirtualMemoryCard
{
    MemoryCardState state = MemoryCardState::Ready; // Ready, Unformatted, NotPs2Card or Error
    u32 capacity_bytes = 8000 * 1024;               // a formatted 8 MB card's free space
    PathString folder;                              // a host folder, with a trailing separator

    // Kept by fs: what the card holds, in creation order (folders before their files).
    struct Entry
    {
        PathString path; // on the card, without the leading '/'
        u32 bytes = 0;
        bool is_directory = false;
    };
    static constexpr u32 kMaxEntries = 32;
    Entry entries[kMaxEntries];
    u32 entry_count = 0;
};

// Null pulls the card. Mounts mc0/ and mc1/ on first use (PC games never see cards).
void install_virtual_memory_card(MemoryCardPort port, VirtualMemoryCard* card);
#endif // EMBER_PLATFORM_PC

} // namespace detail
} // namespace ember::sys::fs
