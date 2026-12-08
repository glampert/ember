// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: save-test: memory cards and save storage end to end (the M2 gate: saves round-trip on
//        memory card and file, including a simulated write failure). It probes both MEMORY CARD
//        slots and checks what it finds against --expect-cards, formats blank scratch cards when
//        asked, and checks a file round trip on every scratch card. Then, through SaveStorage on
//        every scratch card and the file device (user/save-test/): a save, a second save cut
//        short by a write fault (the first must still read back), a third save, its read and the
//        slot list, while frames keep being drawn. --verify-only reads back the third save a
//        previous run left on each scratch card instead. The log ends with "save-test: PASS" or "save-test: FAIL".
//
//   save-test [--expect-cards none|1|2|both] [--expect-file yes|no] [--format] [--probe-only]
//             [--verify-only] [--fault-after-bytes N] [--fault-once]      (fault: 3000, sticky)
//
// Safety: it writes only to a card that carries its marker (EMBER-SAVETEST/scratch.txt), and only
// --format writes the marker, on a card that was blank. A card holding anyone's saves is never
// blank, so it is never written (testing.md: scratch cards only).
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/memory_card.hpp"
#include "ember/engine/sys/save.hpp"
#include "ember/engine/time/time.hpp"

#include <cstring>

using namespace ember;
using sys::fs::MemoryCardInfo;
using sys::fs::MemoryCardPort;
using sys::fs::MemoryCardState;
namespace save = sys::save;

namespace
{

constexpr MemoryCardPort kPorts[] = { MemoryCardPort::Port0, MemoryCardPort::Port1 };
constexpr const char* kMarkerFolder = "EMBER-SAVETEST/";
constexpr const char* kMarkerText = "Ember save-test scratch card. Anything here may be erased.\n";
constexpr u32 kSaveBytes = 20000;
constexpr u32 kMaxTargets = sys::fs::kMemoryCardPorts + 1;
constexpr u32 kWaitFrames = 60 * 60; // a minute: an operation that takes longer has hung

// A save's contents: text-like (it deflates), different for every version.
void fill_save(Array<u8>& data, u32 version)
{
    data.resize(kSaveBytes);
    u32 state = 0x9E3779B9u * version;
    for (u8& byte : data)
    {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<u8>('a' + (state >> 24) % 20);
    }
}

u32 ms_since(u64 start)
{
    return static_cast<u32>(time::ticks_to_ms(time::now() - start));
}

u32 slot_number(MemoryCardPort port)
{
    return sys::fs::memory_card_index(port) + 1;
}

bool has_card(const MemoryCardInfo& info)
{
    return info.state != MemoryCardState::NoCard && info.state != MemoryCardState::NoDriver;
}

void log_card(const char* when, const MemoryCardInfo& info)
{
    log::info(log::Channel::Game, "save-test: %s: slot %u: %s, %u KiB free, generation %u (mcGetInfo %d)", when,
              slot_number(info.port), sys::fs::memory_card_state_name(info.state), info.free_bytes / 1024,
              info.generation, info.last_result);
}

// "mc0/EMBER-SAVETEST/<name>"
sys::fs::PathString card_file(MemoryCardPort port, const char* name)
{
    sys::fs::PathString path;
    path.format("%s%s%s", sys::fs::memory_card_prefix(port), kMarkerFolder, name);
    return path;
}

bool write_text(const char* path, const char* text)
{
    sys::fs::WriteFile file;
    const u32 bytes = static_cast<u32>(std::strlen(text));
    if (!file.open(path, sys::fs::WriteMode::Truncate))
    {
        return false;
    }

    const bool wrote = file.write(text, bytes) == bytes;
    return file.close() && wrote;
}

bool read_matches(const char* path, const char* text)
{
    sys::fs::ReadFile file;
    if (!file.open(path))
    {
        return false;
    }

    const u32 bytes = static_cast<u32>(std::strlen(text));
    char buffer[128] = {};
    return bytes < sizeof(buffer) && file.size() == bytes && file.read(buffer, bytes) == bytes &&
           std::memcmp(buffer, text, bytes) == 0;
}

} // namespace

class SaveTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: save-test";
        config.user_folder = "save-test";
        config.memory_cards = true;
        return config;
    }

    bool init() override
    {
        m_failures = 0;
        run_card_checks();
        if (sys::cmdline::has_flag("--probe-only") || !start_saves())
        {
            finish();
        }
        return true;
    }

    void update(const game::FrameInfo&) override
    {
        if (m_done)
        {
            return;
        }

        ++m_frames;
        const save::Result result = m_storage.poll();
        if (result == save::Result::Pending)
        {
            if (m_frames - m_step_frame > kWaitFrames)
            {
                fail("a save operation did not finish within a minute");
                finish();
            }
            return;
        }

        step(result);
    }

    void shutdown() override
    {
        m_storage.shutdown();
        m_data.shutdown();
        m_back.shutdown();
    }

    void render(renderer::Renderer& renderer) override
    {
        renderer.set_clear_color(m_failures == 0 ? Color::opaque(0x10, 0x80, 0x10) : Color::opaque(0xC0, 0x10, 0x10));
    }

private:
    void fail(const char* what)
    {
        log::error(log::Channel::Game, "save-test: FAILED: %s", what);
        ++m_failures;
    }

    void check(bool ok, const char* what)
    {
        if (!ok)
        {
            fail(what);
        }
    }

    void run_card_checks()
    {
        if (!sys::fs::memory_cards_started())
        {
            fail("the memory card drivers did not start");
            return;
        }

        MemoryCardInfo cards[sys::fs::kMemoryCardPorts];
        for (MemoryCardPort port : kPorts)
        {
            const u64 start = time::now();
            cards[sys::fs::memory_card_index(port)] = sys::fs::probe_memory_card(port);
            log_card("probe", cards[sys::fs::memory_card_index(port)]);
            log::info(log::Channel::Game, "save-test: slot %u probed in %u ms", slot_number(port), ms_since(start));

            // The second answer on the same card: 0, with the state kept (the unformatted latch).
            const MemoryCardInfo again = sys::fs::probe_memory_card(port);
            log_card("probe again", again);
            check(again.state == cards[sys::fs::memory_card_index(port)].state, "a second probe changed the state");
        }

        check_expectation(cards);
        if (sys::cmdline::has_flag("--probe-only"))
        {
            return;
        }

        for (MemoryCardPort port : kPorts)
        {
            MemoryCardInfo& info = cards[sys::fs::memory_card_index(port)];
            if (info.state == MemoryCardState::Unformatted && sys::cmdline::has_flag("--format"))
            {
                format_scratch(info);
            }

            if (info.state == MemoryCardState::Ready)
            {
                check_scratch_files(info);
            }
        }
    }

    void check_expectation(const MemoryCardInfo (&cards)[sys::fs::kMemoryCardPorts])
    {
        const char* expect = sys::cmdline::flag_value("--expect-cards");
        if (expect == nullptr)
        {
            return;
        }

        const bool slot1 = has_card(cards[0]);
        const bool slot2 = has_card(cards[1]);
        bool matches = false;
        if (std::strcmp(expect, "none") == 0)
        {
            matches = !slot1 && !slot2;
        }
        else if (std::strcmp(expect, "1") == 0)
        {
            matches = slot1 && !slot2;
        }
        else if (std::strcmp(expect, "2") == 0)
        {
            matches = !slot1 && slot2;
        }
        else if (std::strcmp(expect, "both") == 0)
        {
            matches = slot1 && slot2;
        }

        log::info(log::Channel::Game, "save-test: expected cards: %s; slot 1 %s, slot 2 %s", expect,
                  slot1 ? "has a card" : "is empty", slot2 ? "has a card" : "is empty");
        check(matches, "the cards found are not the ones expected");
    }

    void format_scratch(MemoryCardInfo& info)
    {
        const u64 start = time::now();
        const bool formatted = sys::fs::format_memory_card(info.port, info.generation);
        log::info(log::Channel::Game, "save-test: slot %u: format %s in %u ms", slot_number(info.port),
                  formatted ? "succeeded" : "failed", ms_since(start));
        check(formatted, "formatting a blank card failed");

        info = sys::fs::probe_memory_card(info.port);
        log_card("after format", info);
        check(info.state == MemoryCardState::Ready, "a formatted card is not ready");

        // A stale generation is refused even on a blank card; a ready card is refused outright.
        check(!sys::fs::format_memory_card(info.port, info.generation), "a ready card was formatted again");

        const sys::fs::PathString marker = card_file(info.port, "scratch.txt");
        check(write_text(marker.c_str(), kMarkerText), "writing the scratch marker failed");
    }

    void check_scratch_files(const MemoryCardInfo& info)
    {
        const sys::fs::PathString marker = card_file(info.port, "scratch.txt");
        if (!read_matches(marker.c_str(), kMarkerText))
        {
            log::warning(log::Channel::Game, "save-test: slot %u has no scratch marker: not writing to it",
                         slot_number(info.port));
            check(!sys::cmdline::has_flag("--format"), "a card that should be scratch has no marker");
            return;
        }
        m_scratch[sys::fs::memory_card_index(info.port)] = true;

        // A file round trip, then a rewrite of the same file (delete, then create on a card).
        const sys::fs::PathString probe = card_file(info.port, "round-trip.txt");
        const u64 start = time::now();
        check(write_text(probe.c_str(), "first version of the file\n"), "writing a card file failed");
        check(read_matches(probe.c_str(), "first version of the file\n"), "a card file read back wrong");
        check(write_text(probe.c_str(), "second\n"), "rewriting a card file failed");
        check(read_matches(probe.c_str(), "second\n"), "a rewritten card file read back wrong");
        check(sys::fs::exists(probe.c_str()), "a card file does not exist");
        check(sys::fs::remove(probe.c_str()), "removing a card file failed");
        check(!sys::fs::exists(probe.c_str()), "a removed card file still exists");
        log::info(log::Channel::Game, "save-test: slot %u: file round trip in %u ms", slot_number(info.port),
                  ms_since(start));

        const MemoryCardInfo after = sys::fs::probe_memory_card(info.port);
        log_card("after files", after);
        check(after.generation == info.generation, "file commands changed the card's generation");
    }

    // ---- Save storage, one operation per step, polled every frame ----

    enum class Step : u8
    {
        Scan,
        WriteFirst,
        WriteCut,
        ReadFirst,
        WriteThird,
        ReadThird,
        Query,
        Next, // the next target
    };

    bool start_saves()
    {
        save::StorageConfig config;
        config.card_dir = "EMBER-SAVETEST";
        config.file_root = "user/save-test/";
        config.icon_style.title_line1 = "Ember";
        config.icon_style.title_line2 = "save-test";
        config.game_version = 1;
        config.slot_count = 2;
        config.max_save_bytes = 64 * 1024;

        if (!m_storage.init(config) || !m_data.init(config.max_save_bytes, mem::Tag::Game) ||
            !m_back.init(config.max_save_bytes, mem::Tag::Game))
        {
            fail("save storage did not start");
            return false;
        }

        m_verify_only = sys::cmdline::has_flag("--verify-only");
        m_fault.bytes_before_fault = sys::cmdline::flag_u32("--fault-after-bytes", 3000);
        m_fault.sticky = !sys::cmdline::has_flag("--fault-once");
        begin(Step::Scan, m_storage.begin_scan());
        return true;
    }

    void begin(Step next, bool started)
    {
        m_step = next;
        m_step_frame = m_frames;
        m_step_start = time::now();
        if (!started)
        {
            fail("a save operation did not start");
            finish();
        }
    }

    const char* target_name() const
    {
        return m_target.kind == save::DeviceKind::File ? "file"
                                                       : (m_target.port == MemoryCardPort::Port0 ? "card 1" : "card 2");
    }

    void expect(save::Result result, save::Result wanted, const char* what)
    {
        log::info(log::Channel::Game, "save-test: %s: %s: %s in %u ms over %u frames", target_name(), what,
                  save::result_name(result), static_cast<u32>(time::ticks_to_ms(time::now() - m_step_start)),
                  m_frames - m_step_frame);
        if (result != wanted)
        {
            log::error(log::Channel::Game, "save-test: %s: %s: expected %s (%s)", target_name(), what,
                       save::result_name(wanted), m_storage.last_error());
            ++m_failures;
        }
    }

    bool read_back(u32 version)
    {
        fill_save(m_data, version);
        return m_back.size() == m_data.size() && std::memcmp(m_back.data(), m_data.data(), m_data.size()) == 0;
    }

    void step(save::Result result)
    {
        switch (m_step)
        {
        case Step::Scan:
        {
            check(result == save::Result::Ok, "the scan failed");
            m_targets_count = 0;
            for (const save::MemoryCardSlot& card : m_storage.memory_cards())
            {
                if (card.info.state == MemoryCardState::Ready && m_scratch[sys::fs::memory_card_index(card.info.port)])
                {
                    m_targets[m_targets_count++] = save::Target::card(card.info);
                }
            }

            const char* expect_file = sys::cmdline::flag_value("--expect-file");
            if (expect_file != nullptr)
            {
                check(m_storage.file_available() == (std::strcmp(expect_file, "yes") == 0),
                      "the file device is not as expected");
            }
            if (m_storage.file_available())
            {
                // Each PCSX2 run has a host: folder of its own: only cards keep saves between runs.
                if (!m_verify_only)
                {
                    m_targets[m_targets_count++] = save::Target::file();
                }
            }
            else
            {
                // Without user/ (a disc), a file save says so and writes nothing.
                fill_save(m_data, 1);
                const bool started = m_storage.begin_write(save::Target::file(), save::Slot{ 0 },
                                                           { m_data.data(), m_data.size() }, "no device");
                check(started && wait_now() == save::Result::NoDevice, "a file save without user/ did not fail");
            }

            log::info(log::Channel::Game, "save-test: %u save targets", m_targets_count);
            m_next_target = 0;
            next_target();
            return;
        }

        case Step::WriteFirst:
            expect(result, save::Result::Ok, "first save");
            sys::fs::detail::set_write_fault(&m_fault);
            fill_save(m_data, 2);
            begin(Step::WriteCut,
                  m_storage.begin_write(m_target, save::Slot{ 0 }, { m_data.data(), m_data.size() }, "v2"));
            return;

        case Step::WriteCut:
            check(sys::fs::detail::write_fault_tripped(), "the write fault did not trip");
            sys::fs::detail::set_write_fault(nullptr);
            expect(result, save::Result::WriteFailed, "second save, cut short");
            begin(Step::ReadFirst, m_storage.begin_read(m_target, save::Slot{ 0 }, m_back));
            return;

        case Step::ReadFirst:
            expect(result, save::Result::Ok, "read after the cut save");
            check(read_back(1), "the first save did not survive the cut second save");
            fill_save(m_data, 3);
            begin(Step::WriteThird,
                  m_storage.begin_write(m_target, save::Slot{ 0 }, { m_data.data(), m_data.size() }, "v3"));
            return;

        case Step::WriteThird:
            expect(result, save::Result::Ok, "third save");
            begin(Step::ReadThird, m_storage.begin_read(m_target, save::Slot{ 0 }, m_back));
            return;

        case Step::ReadThird:
            expect(result, save::Result::Ok, "read the third save");
            check(read_back(3), "the third save read back wrong");
            begin(Step::Query, m_storage.begin_query(m_target));
            return;

        case Step::Query:
        {
            expect(result, save::Result::Ok, "slot list");
            const save::SlotInfo& slot = m_storage.slots()[0];
            check(slot.state == save::SlotState::Valid && slot.label.view() == "v3" && slot.bytes == kSaveBytes,
                  "the slot list does not show the third save");
            next_target();
            return;
        }

        case Step::Next: return;
        }
    }

    void next_target()
    {
        if (m_next_target == m_targets_count)
        {
            finish();
            return;
        }

        m_target = m_targets[m_next_target++];
        if (m_verify_only)
        {
            // What a previous run left: its third save.
            begin(Step::ReadThird, m_storage.begin_read(m_target, save::Slot{ 0 }, m_back));
            return;
        }

        fill_save(m_data, 1);
        begin(Step::WriteFirst,
              m_storage.begin_write(m_target, save::Slot{ 0 }, { m_data.data(), m_data.size() }, "v1"));
    }

    // A blocking wait, for the one check made outside the frame loop.
    save::Result wait_now()
    {
        save::Result result = m_storage.poll();
        for (u32 i = 0; result == save::Result::Pending && i < 10'000; ++i)
        {
            sys::sleep_us(1000);
            result = m_storage.poll();
        }
        return result;
    }

    void finish()
    {
        m_done = true;
        log::info(log::Channel::Game, "save-test: %s (%u failures)", m_failures == 0 ? "PASS" : "FAIL", m_failures);
        request_quit();
    }

    u32 m_failures = 0;
    bool m_scratch[sys::fs::kMemoryCardPorts] = {};

    save::SaveStorage m_storage;
    Array<u8> m_data;
    Array<u8> m_back;
    sys::fs::detail::WriteFault m_fault;
    bool m_verify_only = false;
    save::Target m_targets[kMaxTargets];
    u32 m_targets_count = 0;
    u32 m_next_target = 0;
    save::Target m_target;
    Step m_step = Step::Next;
    u32 m_frames = 0;
    u32 m_step_frame = 0;
    u64 m_step_start = 0;
    bool m_done = false;
};

EMBER_IMPL_GAME_MAIN(SaveTest)
