// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: save_storage_tests.cpp
// Brief: SaveStorage (engine/sys/save.hpp): round trips on the file device (both platforms,
//        user/save-tests/), every A/B recovery case through the write fault, other game versions,
//        the lazy thread; on PC also virtual memory cards: none, either slot, both, blank ones
//        formatted, full ones, swapped ones, and the icons.
// ================================================================================================

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/save.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/time/time.hpp"

#include <cstring>

using namespace ember;
using namespace ember::sys;
using save::Result;
using save::SaveStorage;
using save::Slot;
using save::SlotState;
using save::Target;

namespace
{

constexpr const char* kFileRoot = "user/save-tests/";
constexpr u32 kGame = 3;
constexpr u32 kMaxSave = 64 * 1024;
constexpr u32 kWaitMs = 30'000;

u32 next_random(u32& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// Random bytes do not deflate: the payload is stored, so a copy is 96 + size bytes exactly.
void fill_random(Array<u8>& data, u32 bytes, u32 seed)
{
    data.resize(bytes);
    u32 state = seed;
    for (u8& byte : data)
    {
        byte = static_cast<u8>(next_random(state) >> 24);
    }
}

void fill_text(Array<u8>& data, u32 bytes, u32 seed)
{
    data.resize(bytes);
    for (u32 i = 0; i < bytes; ++i)
    {
        data[i] = static_cast<u8>('a' + (i * 7 + seed) % 13);
    }
}

std::span<const u8> view(const Array<u8>& data)
{
    return { data.data(), data.size() };
}

bool same(const Array<u8>& a, const Array<u8>& b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size()) == 0;
}

// Polls until the operation ends, sleeping so the save thread (below main) runs.
Result wait(SaveStorage& storage)
{
    const u64 deadline = time::now() + time::ms_to_ticks(kWaitMs);
    Result result = storage.poll();
    while (result == Result::Pending && time::now() < deadline)
    {
        sys::sleep_us(1000);
        result = storage.poll();
    }
    return result;
}

save::StorageConfig file_config(u32 game_version = kGame)
{
    save::StorageConfig config;
    config.file_root = kFileRoot;
    config.card_dir = "EMBER-TEST";
    config.game_version = game_version;
    config.slot_count = 4;
    config.max_save_bytes = kMaxSave;
    return config;
}

Result write(SaveStorage& storage, const Target& target, Slot slot, const Array<u8>& data, const char* label = "test",
             bool allow_in_place = false)
{
    if (!storage.begin_write(target, slot, view(data), label, 42, allow_in_place))
    {
        return storage.poll();
    }
    return wait(storage);
}

Result read(SaveStorage& storage, const Target& target, Slot slot, Array<u8>& out)
{
    if (!storage.begin_read(target, slot, out))
    {
        return storage.poll();
    }
    return wait(storage);
}

Result query(SaveStorage& storage, const Target& target)
{
    return storage.begin_query(target) ? wait(storage) : storage.poll();
}

void erase_all(SaveStorage& storage, const Target& target)
{
    for (u32 i = 0; i < 4; ++i)
    {
        if (storage.begin_erase(target, Slot{ i }))
        {
            wait(storage);
        }
    }
}

// The file device's copies of a slot, for tests that damage or restore them.
fs::PathString copy_path(Slot slot, char copy)
{
    fs::PathString path;
    path.format("%sslot%02u_%c.sav", kFileRoot, save::slot_index(slot), copy);
    return path;
}

bool read_file(const char* path, Array<u8>& out)
{
    fs::ReadFile file;
    if (!file.open(path) || file.size() > out.capacity())
    {
        return false;
    }
    out.resize(static_cast<u32>(file.size()));
    return file.read(out.data(), out.size()) == out.size();
}

bool write_file(const char* path, const Array<u8>& bytes)
{
    fs::WriteFile file;
    const bool wrote =
        file.open(path, fs::WriteMode::Truncate) && file.write(bytes.data(), bytes.size()) == bytes.size();
    return file.close() && wrote;
}

void clean_files(SaveStorage& storage)
{
    erase_all(storage, Target::file());
    fs::remove_directory("user/save-tests");
}

} // namespace

EMBER_TEST(SaveStorage, NothingUntilTheFirstRequest)
{
    const mem::Stats before = mem::tag_stats(mem::Tag::Save);
    {
        SaveStorage storage;
        EMBER_REQUIRE(storage.init(file_config()));
        EMBER_CHECK(!storage.stats().thread_started);
        EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Save).count, before.count);
        EMBER_CHECK(storage.poll() == Result::None);

        EMBER_REQUIRE(storage.begin_scan());
        EMBER_CHECK(storage.stats().thread_started);
        EMBER_CHECK(wait(storage) == Result::Ok);
        EMBER_CHECK(storage.file_available());
        EMBER_CHECK_EQ(storage.memory_cards().size(), 2u);
    }
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Save).count, before.count);
}

EMBER_TEST(SaveStorage, BadConfigurations)
{
    SaveStorage storage;
    save::StorageConfig config = file_config();
    config.slot_count = 0;
    EMBER_CHECK(!storage.init(config));

    config = file_config();
    config.card_dir = "lower-case";
    EMBER_CHECK(!storage.init(config));

    config = file_config();
    config.icon_style.title_line1 = "A title far too long for the browser";
    EMBER_CHECK(!storage.init(config));
}

EMBER_TEST(SaveStorage, FileRoundTrip)
{
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    Array<u8> data{ kMaxSave, mem::Tag::Tests };
    Array<u8> back{ kMaxSave, mem::Tag::Tests };

    // Compressible, then random (stored as is).
    fill_text(data, 20000, 1);
    EMBER_CHECK(write(storage, Target::file(), Slot{ 1 }, data, "first") == Result::Ok);
    EMBER_CHECK(read(storage, Target::file(), Slot{ 1 }, back) == Result::Ok);
    EMBER_CHECK(same(data, back));
    EMBER_CHECK(!storage.recovered_older());

    Array<u8> file{ kMaxSave + 128, mem::Tag::Tests };
    EMBER_CHECK(read_file(copy_path(Slot{ 1 }, 'a').c_str(), file));
    EMBER_CHECK(file.size() < 20000u / 4u); // deflated

    fill_random(data, 3000, 2);
    EMBER_CHECK(write(storage, Target::file(), Slot{ 1 }, data, "second") == Result::Ok);
    EMBER_CHECK(read(storage, Target::file(), Slot{ 1 }, back) == Result::Ok);
    EMBER_CHECK(same(data, back));

    // One copy at rest: the second save went to B and A was removed.
    EMBER_CHECK(!fs::exists(copy_path(Slot{ 1 }, 'a').c_str()));
    EMBER_CHECK(read_file(copy_path(Slot{ 1 }, 'b').c_str(), file));
    EMBER_CHECK_EQ(file.size(), 96u + 3000u);

    // An empty save is a save.
    data.resize(0);
    EMBER_CHECK(write(storage, Target::file(), Slot{ 2 }, data) == Result::Ok);
    back.resize(5);
    EMBER_CHECK(read(storage, Target::file(), Slot{ 2 }, back) == Result::Ok);
    EMBER_CHECK_EQ(back.size(), 0u);

    // What the slots hold.
    EMBER_REQUIRE(query(storage, Target::file()) == Result::Ok);
    const std::span<const save::SlotInfo> slots = storage.slots();
    EMBER_REQUIRE(slots.size() == 4u);
    EMBER_CHECK(slots[0].state == SlotState::Empty);
    EMBER_CHECK(slots[1].state == SlotState::Valid);
    EMBER_CHECK_EQ(slots[1].bytes, 3000u);
    EMBER_CHECK_EQ(slots[1].sequence, 2u);
    EMBER_CHECK_EQ(slots[1].user_stamp, 42u);
    EMBER_CHECK(slots[1].label.view() == "second");
    EMBER_CHECK(slots[2].state == SlotState::Valid);
    EMBER_CHECK(slots[3].state == SlotState::Empty);

    EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Empty);
    EMBER_REQUIRE(storage.begin_erase(Target::file(), Slot{ 1 }));
    EMBER_CHECK(wait(storage) == Result::Ok);
    EMBER_CHECK(read(storage, Target::file(), Slot{ 1 }, back) == Result::Empty);

    clean_files(storage);
}

EMBER_TEST(SaveStorage, TooLargeAndBusy)
{
    SaveStorage storage;
    save::StorageConfig config = file_config();
    config.max_save_bytes = 1000;
    EMBER_REQUIRE(storage.init(config));

    Array<u8> data{ 2000, mem::Tag::Tests };
    fill_random(data, 1001, 3);
    EMBER_CHECK(!storage.begin_write(Target::file(), Slot{ 0 }, view(data), "big"));
    EMBER_CHECK(storage.poll() == Result::TooLarge);

    // One operation at a time: nothing starts until poll() has collected the last one.
    fill_random(data, 1000, 3);
    EMBER_REQUIRE(storage.begin_write(Target::file(), Slot{ 0 }, view(data), "fits"));
    EMBER_CHECK(storage.busy());
    EMBER_CHECK(!storage.begin_scan());
    EMBER_CHECK(wait(storage) == Result::Ok);
    EMBER_CHECK(!storage.busy());

    // A read buffer smaller than the largest save is refused (Debug asserts it first).
    clean_files(storage);
}

EMBER_TEST(SaveStorage, ShutdownWaitsForTheWrite)
{
    Array<u8> data{ kMaxSave, mem::Tag::Tests };
    fill_text(data, kMaxSave, 4);
    {
        SaveStorage storage;
        EMBER_REQUIRE(storage.init(file_config()));
        EMBER_REQUIRE(storage.begin_write(Target::file(), Slot{ 3 }, view(data), "at exit"));
        storage.shutdown(); // waits, frees
        EMBER_CHECK(!storage.initialized());
    }

    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    EMBER_CHECK(read(storage, Target::file(), Slot{ 3 }, back) == Result::Ok);
    EMBER_CHECK(same(data, back));
    clean_files(storage);
}

EMBER_TEST(SaveStorage, OtherGameVersions)
{
    Array<u8> data{ 1000, mem::Tag::Tests };
    fill_text(data, 1000, 5);
    {
        SaveStorage storage;
        EMBER_REQUIRE(storage.init(file_config(kGame)));
        EMBER_CHECK(write(storage, Target::file(), Slot{ 0 }, data) == Result::Ok);
    }

    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config(kGame + 1)));
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Incompatible);
    EMBER_CHECK_EQ(back.size(), 0u);
    EMBER_REQUIRE(query(storage, Target::file()) == Result::Ok);
    EMBER_CHECK(storage.slots()[0].state == SlotState::Incompatible);

    // Saving over it is allowed, and wins.
    EMBER_CHECK(write(storage, Target::file(), Slot{ 0 }, data) == Result::Ok);
    EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Ok);
    clean_files(storage);
}

// The gate: a write that fails at any point leaves the previous save readable.
EMBER_TEST(SaveStorage, FailedWritesKeepThePreviousSave)
{
    constexpr u32 kBytes = 4000;
    constexpr u32 kCopyBytes = 96 + kBytes; // random data: stored
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));

    Array<u8> v1{ kMaxSave, mem::Tag::Tests };
    Array<u8> v2{ kMaxSave, mem::Tag::Tests };
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    fill_random(v1, kBytes, 10);
    fill_random(v2, kBytes, 11);

    for (const bool sticky : { false, true })
    {
        for (const u32 cut : { 0u, 1u, 95u, 96u, 97u, kCopyBytes / 2, kCopyBytes - 1 })
        {
            EMBER_REQUIRE(write(storage, Target::file(), Slot{ 0 }, v1, "v1") == Result::Ok);

            fs::detail::WriteFault fault;
            fault.bytes_before_fault = cut;
            fault.sticky = sticky;
            fs::detail::set_write_fault(&fault);
            const Result failed = write(storage, Target::file(), Slot{ 0 }, v2, "v2");
            const bool tripped = fs::detail::write_fault_tripped();
            fs::detail::set_write_fault(nullptr);

            EMBER_CHECK(tripped);
            EMBER_CHECK(failed == Result::WriteFailed);
            EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Ok);
            EMBER_CHECK(same(v1, back));
            EMBER_REQUIRE(query(storage, Target::file()) == Result::Ok);
            EMBER_CHECK(storage.slots()[0].label.view() == "v1");

            // The next save replaces whatever the failure left.
            EMBER_CHECK(write(storage, Target::file(), Slot{ 0 }, v2, "v2") == Result::Ok);
            EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Ok);
            EMBER_CHECK(same(v2, back));
        }
    }

    // A fault the whole copy fits under never trips.
    EMBER_REQUIRE(write(storage, Target::file(), Slot{ 0 }, v1, "v1") == Result::Ok);
    fs::detail::WriteFault roomy;
    roomy.bytes_before_fault = kCopyBytes;
    fs::detail::set_write_fault(&roomy);
    EMBER_CHECK(write(storage, Target::file(), Slot{ 0 }, v2, "v2") == Result::Ok);
    EMBER_CHECK(!fs::detail::write_fault_tripped());
    fs::detail::set_write_fault(nullptr);

    clean_files(storage);
}

EMBER_TEST(SaveStorage, DamagedNewestFallsBackToTheOlderCopy)
{
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    Array<u8> v1{ kMaxSave, mem::Tag::Tests };
    Array<u8> v2{ kMaxSave, mem::Tag::Tests };
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    Array<u8> copy_a{ kMaxSave + 128, mem::Tag::Tests };
    Array<u8> copy_b{ kMaxSave + 128, mem::Tag::Tests };
    fill_text(v1, 9000, 20);
    fill_text(v2, 9000, 21);

    // Both copies intact (a save interrupted after its new copy, before the old one went).
    EMBER_REQUIRE(write(storage, Target::file(), Slot{ 0 }, v1, "v1") == Result::Ok);
    EMBER_REQUIRE(read_file(copy_path(Slot{ 0 }, 'a').c_str(), copy_a));
    EMBER_REQUIRE(write(storage, Target::file(), Slot{ 0 }, v2, "v2") == Result::Ok);
    EMBER_REQUIRE(write_file(copy_path(Slot{ 0 }, 'a').c_str(), copy_a));
    EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Ok);
    EMBER_CHECK(same(v2, back));

    // The newest copy's payload goes bad, its header still intact: the older copy is read.
    EMBER_REQUIRE(read_file(copy_path(Slot{ 0 }, 'b').c_str(), copy_b));
    copy_b[copy_b.size() - 10] ^= 0x01;
    EMBER_REQUIRE(write_file(copy_path(Slot{ 0 }, 'b').c_str(), copy_b));
    EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Ok);
    EMBER_CHECK(storage.recovered_older());
    EMBER_CHECK(same(v1, back));

    // Both bad: corrupt.
    copy_a[copy_a.size() - 10] ^= 0x01;
    EMBER_REQUIRE(write_file(copy_path(Slot{ 0 }, 'a').c_str(), copy_a));
    EMBER_CHECK(read(storage, Target::file(), Slot{ 0 }, back) == Result::Corrupt);

    // Headers gone too.
    copy_a[0] ^= 0xFF;
    copy_b[0] ^= 0xFF;
    EMBER_REQUIRE(write_file(copy_path(Slot{ 0 }, 'a').c_str(), copy_a));
    EMBER_REQUIRE(write_file(copy_path(Slot{ 0 }, 'b').c_str(), copy_b));
    EMBER_REQUIRE(query(storage, Target::file()) == Result::Ok);
    EMBER_CHECK(storage.slots()[0].state == SlotState::Corrupt);

    clean_files(storage);
}

#if EMBER_PLATFORM_PC

namespace
{

// A virtual card in user/save-tests/cards/<name>/ (memory_card.hpp), pulled and emptied at the end.
class TestCard final
{
public:
    TestCard(fs::MemoryCardPort port, const char* name, fs::MemoryCardState state, u32 capacity = 8000 * 1024)
        : m_port{ port }
    {
        m_folder.format("user/save-tests/cards/%s", name);
        fs::PathString keep;
        keep.format("%s/.keep", m_folder.c_str());
        Array<u8> nothing{ 1, mem::Tag::Tests };
        write_file(keep.c_str(), nothing);

        fs::ResolvedPath resolved;
        fs::resolve(keep.c_str(), resolved);
        m_card.folder.assign(resolved.path.view().substr(0, resolved.path.size() - 5));
        fs::remove(keep.c_str());

        m_card.state = state;
        m_card.capacity_bytes = capacity;
        fs::detail::install_virtual_memory_card(port, &m_card);
    }

    ~TestCard()
    {
        fs::detail::install_virtual_memory_card(m_port, nullptr);
        m_card.state = fs::MemoryCardState::Unformatted;
        fs::detail::install_virtual_memory_card(m_port, &m_card);
        fs::format_memory_card(m_port, fs::probe_memory_card(m_port).generation);
        fs::detail::install_virtual_memory_card(m_port, nullptr);
        fs::remove_directory(m_folder.c_str());
        fs::remove_directory("user/save-tests/cards");
        fs::remove_directory("user/save-tests");
    }

    TestCard(const TestCard&) = delete;
    TestCard& operator=(const TestCard&) = delete;

    void reinsert()
    {
        fs::detail::install_virtual_memory_card(m_port, nullptr);
        fs::detail::install_virtual_memory_card(m_port, &m_card);
    }

private:
    fs::MemoryCardPort m_port;
    fs::PathString m_folder;
    fs::detail::VirtualMemoryCard m_card;
};

// The default square, counting its runs.
class CountingIcon final : public save::IconGenerator
{
public:
    void texture(std::span<Rgb555> texels) const override
    {
        ++m_calls;
        IconGenerator::texture(texels);
    }

    u32 calls() const { return m_calls; }

private:
    mutable u32 m_calls = 0;
};

const save::MemoryCardSlot& scanned(SaveStorage& storage, fs::MemoryCardPort port)
{
    storage.begin_scan();
    wait(storage);
    return storage.memory_cards()[fs::memory_card_index(port)];
}

} // namespace

EMBER_TEST(SaveStorage, NoCards)
{
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    EMBER_REQUIRE(storage.begin_scan());
    EMBER_REQUIRE(wait(storage) == Result::Ok);
    for (const save::MemoryCardSlot& card : storage.memory_cards())
    {
        EMBER_CHECK(card.info.state == fs::MemoryCardState::NoCard);
        EMBER_CHECK(!card.has_saves);
    }

    Array<u8> data{ 100, mem::Tag::Tests };
    fill_text(data, 100, 1);
    const Target card = Target::card(storage.memory_cards()[0].info);
    EMBER_CHECK(write(storage, card, Slot{ 0 }, data) == Result::NoCard);
    EMBER_CHECK(storage.last_error()[0] != '\0');
}

EMBER_TEST(SaveStorage, BlankCardFormattedThenSaved)
{
    TestCard card{ fs::MemoryCardPort::Port1, "blank", fs::MemoryCardState::Unformatted };
    CountingIcon icon;
    save::StorageConfig config = file_config();
    config.icon = &icon;
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(config));

    save::MemoryCardSlot slot = scanned(storage, fs::MemoryCardPort::Port1);
    EMBER_CHECK(slot.info.state == fs::MemoryCardState::Unformatted);
    EMBER_CHECK(scanned(storage, fs::MemoryCardPort::Port0).info.state == fs::MemoryCardState::NoCard);

    Array<u8> data{ kMaxSave, mem::Tag::Tests };
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    fill_text(data, 5000, 2);
    EMBER_CHECK_EQ(icon.calls(), 0u);
    EMBER_CHECK(write(storage, Target::card(slot.info), Slot{ 0 }, data) == Result::Unformatted);
    EMBER_CHECK_EQ(icon.calls(), 1u); // the first card write builds the icon, once for the run

    // A stale generation is refused, then the blank card is formatted.
    EMBER_REQUIRE(storage.begin_format(fs::MemoryCardPort::Port1, slot.info.generation + 1));
    EMBER_CHECK(wait(storage) == Result::CardChanged);
    EMBER_REQUIRE(storage.begin_format(fs::MemoryCardPort::Port1, slot.info.generation));
    EMBER_CHECK(wait(storage) == Result::Ok);

    // The format changed the card: the old target is stale, a new scan has it.
    EMBER_CHECK(write(storage, Target::card(slot.info), Slot{ 0 }, data) == Result::CardChanged);
    slot = scanned(storage, fs::MemoryCardPort::Port1);
    EMBER_REQUIRE(slot.info.state == fs::MemoryCardState::Ready);
    EMBER_CHECK(!slot.has_saves);

    const Target target = Target::card(slot.info);
    EMBER_CHECK(write(storage, target, Slot{ 0 }, data) == Result::Ok);
    EMBER_CHECK_EQ(icon.calls(), 1u);
    EMBER_CHECK_EQ(storage.stats().icon_writes, 2u); // icon.icn, icon.sys
    EMBER_CHECK(fs::exists("mc1/EMBER-TEST/icon.sys"));
    EMBER_CHECK(fs::exists("mc1/EMBER-TEST/icon.icn"));
    EMBER_CHECK(read(storage, target, Slot{ 0 }, back) == Result::Ok);
    EMBER_CHECK(same(data, back));
    EMBER_CHECK(scanned(storage, fs::MemoryCardPort::Port1).has_saves);

    // Once per card: the second save writes no icons, and runs no generator.
    EMBER_CHECK(write(storage, target, Slot{ 1 }, data) == Result::Ok);
    EMBER_CHECK_EQ(storage.stats().icon_writes, 2u);
    EMBER_CHECK_EQ(icon.calls(), 1u);

    // A changed icon file on a card put back in is rewritten; the intact one is not.
    Array<u8> junk{ 16, mem::Tag::Tests };
    fill_text(junk, 16, 9);
    EMBER_REQUIRE(write_file("mc1/EMBER-TEST/icon.icn", junk));
    card.reinsert();
    const Target again = Target::card(scanned(storage, fs::MemoryCardPort::Port1).info);
    EMBER_CHECK(write(storage, again, Slot{ 1 }, data) == Result::Ok);
    EMBER_CHECK_EQ(storage.stats().icon_writes, 3u);
    EMBER_CHECK_EQ(icon.calls(), 1u);

    // File saves never build an icon.
    EMBER_CHECK(write(storage, Target::file(), Slot{ 0 }, data) == Result::Ok);
    EMBER_CHECK_EQ(icon.calls(), 1u);
    erase_all(storage, again);
    clean_files(storage);
}

EMBER_TEST(SaveStorage, SwappedCardsAreNotWritten)
{
    TestCard card{ fs::MemoryCardPort::Port0, "swapped", fs::MemoryCardState::Ready };
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    const Target target = Target::card(scanned(storage, fs::MemoryCardPort::Port0).info);

    Array<u8> data{ 1000, mem::Tag::Tests };
    fill_text(data, 1000, 3);
    card.reinsert();
    EMBER_CHECK(write(storage, target, Slot{ 0 }, data) == Result::CardChanged);
    EMBER_CHECK(!fs::exists("mc0/EMBER-TEST/slot00_a.sav"));

    const Target fresh = Target::card(scanned(storage, fs::MemoryCardPort::Port0).info);
    EMBER_CHECK(write(storage, fresh, Slot{ 0 }, data) == Result::Ok);
    erase_all(storage, fresh);
}

EMBER_TEST(SaveStorage, TwoCardsKeepTheirOwnSaves)
{
    TestCard first{ fs::MemoryCardPort::Port0, "first", fs::MemoryCardState::Ready };
    TestCard second{ fs::MemoryCardPort::Port1, "second", fs::MemoryCardState::Ready };
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    EMBER_REQUIRE(storage.begin_scan());
    EMBER_REQUIRE(wait(storage) == Result::Ok);
    const Target one = Target::card(storage.memory_cards()[0].info);
    const Target two = Target::card(storage.memory_cards()[1].info);

    Array<u8> a{ 2000, mem::Tag::Tests };
    Array<u8> b{ 2000, mem::Tag::Tests };
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    fill_text(a, 2000, 4);
    fill_text(b, 1500, 5);
    EMBER_CHECK(write(storage, one, Slot{ 2 }, a) == Result::Ok);
    EMBER_CHECK(write(storage, two, Slot{ 2 }, b) == Result::Ok);
    EMBER_CHECK(read(storage, one, Slot{ 2 }, back) == Result::Ok);
    EMBER_CHECK(same(a, back));
    EMBER_CHECK(read(storage, two, Slot{ 2 }, back) == Result::Ok);
    EMBER_CHECK(same(b, back));
    EMBER_CHECK_EQ(storage.stats().icon_writes, 4u); // each card has its own icons

    erase_all(storage, one);
    erase_all(storage, two);
}

EMBER_TEST(SaveStorage, FullCards)
{
    // The folder (2 KiB), the icons (34 + 2 KiB) and a 10 KiB save copy (12 KiB): 50 KiB on the
    // first save, then room for no second copy.
    TestCard card{ fs::MemoryCardPort::Port0, "full", fs::MemoryCardState::Ready, 60 * 1024 };
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    const Target target = Target::card(scanned(storage, fs::MemoryCardPort::Port0).info);

    Array<u8> v1{ kMaxSave, mem::Tag::Tests };
    Array<u8> v2{ kMaxSave, mem::Tag::Tests };
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    fill_random(v1, 10 * 1024, 6);
    fill_random(v2, 10 * 1024, 7);
    EMBER_REQUIRE(write(storage, target, Slot{ 0 }, v1) == Result::Ok);

    EMBER_CHECK(write(storage, target, Slot{ 0 }, v2) == Result::NoSpace);
    EMBER_CHECK_EQ(storage.space().needed_bytes, 12u * 1024u);
    EMBER_CHECK_EQ(storage.space().free_bytes, 10u * 1024u);
    EMBER_CHECK(read(storage, target, Slot{ 0 }, back) == Result::Ok);
    EMBER_CHECK(same(v1, back));

    // Asked to, it writes in place: the old copy goes first.
    EMBER_CHECK(write(storage, target, Slot{ 0 }, v2, "v2", true) == Result::Ok);
    EMBER_CHECK(read(storage, target, Slot{ 0 }, back) == Result::Ok);
    EMBER_CHECK(same(v2, back));

    // Too big even in place.
    Array<u8> v3{ kMaxSave, mem::Tag::Tests };
    fill_random(v3, 30 * 1024, 8);
    EMBER_CHECK(write(storage, target, Slot{ 1 }, v3, "v3", true) == Result::NoSpace);
    erase_all(storage, target);
}

EMBER_TEST(SaveStorage, CardWriteFailuresKeepThePreviousSave)
{
    TestCard card{ fs::MemoryCardPort::Port1, "fault", fs::MemoryCardState::Ready };
    SaveStorage storage;
    EMBER_REQUIRE(storage.init(file_config()));
    const Target target = Target::card(scanned(storage, fs::MemoryCardPort::Port1).info);

    Array<u8> v1{ kMaxSave, mem::Tag::Tests };
    Array<u8> v2{ kMaxSave, mem::Tag::Tests };
    Array<u8> back{ kMaxSave, mem::Tag::Tests };
    fill_random(v1, 6000, 12);
    fill_random(v2, 6000, 13);
    EMBER_REQUIRE(write(storage, target, Slot{ 0 }, v1) == Result::Ok); // icons first, before the fault

    // A pulled card: the cut copy stays behind.
    fs::detail::WriteFault fault;
    fault.bytes_before_fault = 3000;
    fault.sticky = true;
    fault.device = fs::Device::MemoryCard;
    fs::detail::set_write_fault(&fault);
    EMBER_CHECK(write(storage, target, Slot{ 0 }, v2) == Result::WriteFailed);
    fs::detail::set_write_fault(nullptr);
    EMBER_CHECK(fs::exists("mc1/EMBER-TEST/slot00_b.sav"));

    EMBER_CHECK(read(storage, target, Slot{ 0 }, back) == Result::Ok);
    EMBER_CHECK(same(v1, back));
    EMBER_CHECK(write(storage, target, Slot{ 0 }, v2) == Result::Ok);
    EMBER_CHECK(read(storage, target, Slot{ 0 }, back) == Result::Ok);
    EMBER_CHECK(same(v2, back));
    erase_all(storage, target);
}

#endif // EMBER_PLATFORM_PC
