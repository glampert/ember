// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card_tests.cpp
// Brief: The memory card device (engine/sys/fs/memory_card.hpp). PC: virtual cards in folders
//        under user/fs-tests/cards/ (zero, one or two cards, blank ones formatted, full ones, pulled
//        ones) through ReadFile/WriteFile on mc0/ and mc1/. PS2: only with --card-tests, which
//        only scratch-card runs pass (testing.md): the drivers, both slots probed, and a file
//        round trip on a card that carries save-test's scratch marker.
// ================================================================================================

#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/memory_card.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::sys;
using fs::MemoryCardInfo;
using fs::MemoryCardPort;
using fs::MemoryCardState;

namespace
{

bool write_text(const char* path, const char* text)
{
    fs::WriteFile file;
    const u32 bytes = static_cast<u32>(std::strlen(text));
    if (!file.open(path, fs::WriteMode::Truncate))
    {
        return false;
    }

    const bool wrote = file.write(text, bytes) == bytes;
    return file.close() && wrote;
}

bool read_matches(const char* path, const char* text)
{
    fs::ReadFile file;
    if (!file.open(path))
    {
        return false;
    }

    const u32 bytes = static_cast<u32>(std::strlen(text));
    char buffer[128] = {};
    return bytes < sizeof(buffer) && file.size() == bytes && file.read(buffer, bytes) == bytes &&
           std::memcmp(buffer, text, bytes) == 0;
}

#if EMBER_PLATFORM_PC

// A virtual card in user/fs-tests/cards/<name>/, installed in a slot; pulled and its files
// removed when the test ends.
class TestCard final
{
public:
    TestCard(MemoryCardPort port, const char* name, MemoryCardState state)
        : m_port{ port }
    {
        m_folder.format("user/fs-tests/cards/%s", name);
        fs::PathString keep;
        keep.format("%s/.keep", m_folder.c_str());
        write_text(keep.c_str(), "");

        fs::ResolvedPath resolved;
        fs::resolve(keep.c_str(), resolved);
        m_card.folder.assign(resolved.path.view().substr(0, resolved.path.size() - 5)); // minus ".keep"
        fs::remove(keep.c_str());

        m_card.state = state;
        fs::detail::install_virtual_memory_card(port, &m_card);
    }

    ~TestCard()
    {
        // Leave the folder empty: newest first, files before their folders.
        fs::detail::install_virtual_memory_card(m_port, nullptr);
        m_card.state = MemoryCardState::Unformatted;
        fs::detail::install_virtual_memory_card(m_port, &m_card);
        const MemoryCardInfo info = fs::probe_memory_card(m_port);
        fs::format_memory_card(m_port, info.generation);
        fs::detail::install_virtual_memory_card(m_port, nullptr);

        fs::remove_directory(m_folder.c_str());
        fs::remove_directory("user/fs-tests/cards"); // the last card's test removes it
        fs::remove_directory("user/fs-tests");
    }

    TestCard(const TestCard&) = delete;
    TestCard& operator=(const TestCard&) = delete;

    fs::detail::VirtualMemoryCard& card() { return m_card; }

private:
    MemoryCardPort m_port;
    fs::PathString m_folder;
    fs::detail::VirtualMemoryCard m_card;
};

#endif // EMBER_PLATFORM_PC

} // namespace

#if EMBER_PLATFORM_PC

EMBER_TEST(MemoryCard, NoCardsByDefault)
{
    for (MemoryCardPort port : { MemoryCardPort::Port0, MemoryCardPort::Port1 })
    {
        const MemoryCardInfo info = fs::probe_memory_card(port);
        EMBER_CHECK(info.state == MemoryCardState::NoCard);
        EMBER_CHECK(info.port == port);
        EMBER_CHECK_EQ(info.free_bytes, 0u);
    }

    EMBER_CHECK(!write_text("mc0/EMBER-TEST/x.txt", "no card"));
    EMBER_CHECK(!fs::exists("mc1/EMBER-TEST/x.txt"));
}

EMBER_TEST(MemoryCard, OneCardInEitherSlot)
{
    {
        TestCard card{ MemoryCardPort::Port1, "slot2", MemoryCardState::Ready };
        EMBER_CHECK(fs::probe_memory_card(MemoryCardPort::Port0).state == MemoryCardState::NoCard);
        const MemoryCardInfo info = fs::probe_memory_card(MemoryCardPort::Port1);
        EMBER_CHECK(info.state == MemoryCardState::Ready);
        EMBER_CHECK_EQ(info.free_bytes, card.card().capacity_bytes);

        EMBER_CHECK(write_text("mc1/EMBER-TEST/a.txt", "slot two"));
        EMBER_CHECK(read_matches("mc1/EMBER-TEST/a.txt", "slot two"));
        EMBER_CHECK(!fs::exists("mc0/EMBER-TEST/a.txt"));
    }

    TestCard card{ MemoryCardPort::Port0, "slot1", MemoryCardState::Ready };
    EMBER_CHECK(fs::probe_memory_card(MemoryCardPort::Port0).state == MemoryCardState::Ready);
    EMBER_CHECK(fs::probe_memory_card(MemoryCardPort::Port1).state == MemoryCardState::NoCard);
    EMBER_CHECK(write_text("mc0/EMBER-TEST/a.txt", "slot one"));
    EMBER_CHECK(read_matches("mc0/EMBER-TEST/a.txt", "slot one"));
}

EMBER_TEST(MemoryCard, TwoCardsKeepTheirOwnFiles)
{
    TestCard first{ MemoryCardPort::Port0, "both1", MemoryCardState::Ready };
    TestCard second{ MemoryCardPort::Port1, "both2", MemoryCardState::Ready };

    EMBER_CHECK(write_text("mc0/EMBER-TEST/save.txt", "on the first card"));
    EMBER_CHECK(write_text("mc1/EMBER-TEST/save.txt", "on the second card"));
    EMBER_CHECK(read_matches("mc0/EMBER-TEST/save.txt", "on the first card"));
    EMBER_CHECK(read_matches("mc1/EMBER-TEST/save.txt", "on the second card"));

    // A folder (2 clusters) and a small file (1 data cluster + 1 entry), as on a formatted card.
    const MemoryCardInfo info = fs::probe_memory_card(MemoryCardPort::Port0);
    EMBER_CHECK_EQ(info.free_bytes, first.card().capacity_bytes - 4u * 1024u);
}

EMBER_TEST(MemoryCard, BlankCardsFormatOnce)
{
    TestCard card{ MemoryCardPort::Port0, "blank", MemoryCardState::Unformatted };
    MemoryCardInfo info = fs::probe_memory_card(MemoryCardPort::Port0);
    EMBER_CHECK(info.state == MemoryCardState::Unformatted);
    EMBER_CHECK(!write_text("mc0/EMBER-TEST/a.txt", "not before a format"));

    // A stale generation is refused: the card may not be the one the player saw.
    EMBER_CHECK(!fs::format_memory_card(MemoryCardPort::Port0, info.generation + 1));
    EMBER_CHECK(fs::format_memory_card(MemoryCardPort::Port0, info.generation));

    const MemoryCardInfo after = fs::probe_memory_card(MemoryCardPort::Port0);
    EMBER_CHECK(after.state == MemoryCardState::Ready);
    EMBER_CHECK(after.generation != info.generation);

    // A ready card is never formatted.
    EMBER_CHECK(!fs::format_memory_card(MemoryCardPort::Port0, after.generation));
    EMBER_CHECK(write_text("mc0/EMBER-TEST/a.txt", "after the format"));
    EMBER_CHECK(read_matches("mc0/EMBER-TEST/a.txt", "after the format"));
}

EMBER_TEST(MemoryCard, OtherCardsHoldNoFiles)
{
    TestCard card{ MemoryCardPort::Port1, "ps1", MemoryCardState::NotPs2Card };
    EMBER_CHECK(fs::probe_memory_card(MemoryCardPort::Port1).state == MemoryCardState::NotPs2Card);
    EMBER_CHECK(
        !fs::format_memory_card(MemoryCardPort::Port1, fs::probe_memory_card(MemoryCardPort::Port1).generation));
    EMBER_CHECK(!write_text("mc1/EMBER-TEST/a.txt", "no"));
}

EMBER_TEST(MemoryCard, TruncateReplacesAndRemoveFrees)
{
    TestCard card{ MemoryCardPort::Port0, "rewrite", MemoryCardState::Ready };
    const u32 capacity = card.card().capacity_bytes;

    EMBER_CHECK(write_text("mc0/EMBER-TEST/a.txt", "a longer first version"));
    EMBER_CHECK(write_text("mc0/EMBER-TEST/a.txt", "short"));
    EMBER_CHECK(read_matches("mc0/EMBER-TEST/a.txt", "short"));

    EMBER_CHECK(fs::remove("mc0/EMBER-TEST/a.txt"));
    EMBER_CHECK(!fs::exists("mc0/EMBER-TEST/a.txt"));
    EMBER_CHECK(fs::remove_directory("mc0/EMBER-TEST"));
    EMBER_CHECK_EQ(fs::probe_memory_card(MemoryCardPort::Port0).free_bytes, capacity);
}

EMBER_TEST(MemoryCard, ThreeOpenFilesAtMost)
{
    TestCard card{ MemoryCardPort::Port0, "handles", MemoryCardState::Ready };
    EMBER_CHECK(write_text("mc0/EMBER-TEST/a.txt", "a"));

    fs::ReadFile files[4];
    EMBER_CHECK(files[0].open("mc0/EMBER-TEST/a.txt"));
    EMBER_CHECK(files[1].open("mc0/EMBER-TEST/a.txt"));
    EMBER_CHECK(files[2].open("mc0/EMBER-TEST/a.txt"));
    EMBER_CHECK(!files[3].open("mc0/EMBER-TEST/a.txt"));

    files[0].close();
    EMBER_CHECK(files[3].open("mc0/EMBER-TEST/a.txt"));
}

EMBER_TEST(MemoryCard, FullCardFailsTheWrite)
{
    TestCard card{ MemoryCardPort::Port0, "full", MemoryCardState::Ready };
    card.card().capacity_bytes = 8 * 1024; // the folder (2 KiB) and 6 KiB for files

    char bytes[4096] = {};
    fs::WriteFile file;
    EMBER_REQUIRE(file.open("mc0/EMBER-TEST/big.bin", fs::WriteMode::Truncate));
    EMBER_CHECK_EQ(file.write(bytes, sizeof(bytes)), 4096u); // 4 KiB + 1 KiB entry: fits in 6
    EMBER_CHECK_EQ(file.write(bytes, sizeof(bytes)), 0u);    // 8 KiB + 1 KiB: does not
    EMBER_CHECK(!file.close());

    const MemoryCardInfo info = fs::probe_memory_card(MemoryCardPort::Port0);
    EMBER_CHECK_EQ(info.free_bytes, 1024u);
}

EMBER_TEST(MemoryCard, PulledCardsKeepTheirFiles)
{
    TestCard card{ MemoryCardPort::Port1, "pulled", MemoryCardState::Ready };
    EMBER_CHECK(write_text("mc1/EMBER-TEST/a.txt", "kept"));
    const u32 before = fs::probe_memory_card(MemoryCardPort::Port1).generation;

    fs::detail::install_virtual_memory_card(MemoryCardPort::Port1, nullptr);
    EMBER_CHECK(fs::probe_memory_card(MemoryCardPort::Port1).state == MemoryCardState::NoCard);
    EMBER_CHECK(!fs::exists("mc1/EMBER-TEST/a.txt"));

    fs::detail::install_virtual_memory_card(MemoryCardPort::Port1, &card.card());
    const MemoryCardInfo info = fs::probe_memory_card(MemoryCardPort::Port1);
    EMBER_CHECK(info.state == MemoryCardState::Ready);
    EMBER_CHECK(info.generation > before + 1); // pulled, then inserted: two changes
    EMBER_CHECK(read_matches("mc1/EMBER-TEST/a.txt", "kept"));
}

#else // EMBER_PLATFORM_PC

// PS2: only on scratch cards (--card-tests): the runner's PCSX2 may hold the user's own cards.
EMBER_TEST(MemoryCard, ScratchCards)
{
    if (!sys::cmdline::has_flag("--card-tests"))
    {
        return;
    }

    EMBER_REQUIRE(fs::memory_cards_started() || fs::start_memory_cards());

    for (MemoryCardPort port : { MemoryCardPort::Port0, MemoryCardPort::Port1 })
    {
        const MemoryCardInfo info = fs::probe_memory_card(port);
        EMBER_CHECK(info.state != MemoryCardState::NoDriver && info.state != MemoryCardState::Error);
        if (info.state != MemoryCardState::Ready)
        {
            continue;
        }

        fs::PathString marker;
        marker.format("%sEMBER-SAVETEST/scratch.txt", fs::memory_card_prefix(port));
        if (!fs::exists(marker.c_str()))
        {
            continue; // not save-test's scratch card: never written
        }

        fs::PathString path;
        path.format("%sEMBER-SAVETEST/unit-test.txt", fs::memory_card_prefix(port));
        EMBER_CHECK(write_text(path.c_str(), "from the unit tests"));
        EMBER_CHECK(read_matches(path.c_str(), "from the unit tests"));
        EMBER_CHECK(fs::remove(path.c_str()));
        EMBER_CHECK(!fs::exists(path.c_str()));
        EMBER_CHECK_EQ(fs::probe_memory_card(port).generation, info.generation);
    }

    // Before the summary line, which ends the run: PCSX2 holds a card written in the last 5 s busy.
    fs::settle_memory_cards();
}

#endif // EMBER_PLATFORM_PC
