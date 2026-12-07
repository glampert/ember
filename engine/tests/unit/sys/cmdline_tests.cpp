// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: cmdline_tests.cpp
// Brief: sys::cmdline's queries over test command lines; the runner's own is restored after each.
// ================================================================================================

#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;

namespace
{

// Replaces the saved command line for one scope, then puts the runner's back.
class ScopedCommandLine final
{
public:
    ScopedCommandLine(int count, const char* const* values)
        : m_count{ sys::cmdline::arg_count() }
        , m_values{ sys::cmdline::args() }
    {
        sys::cmdline::init(count, values);
    }

    ~ScopedCommandLine() { sys::cmdline::init(m_count, m_values); }

    ScopedCommandLine(const ScopedCommandLine&) = delete;
    ScopedCommandLine& operator=(const ScopedCommandLine&) = delete;

private:
    int m_count;
    const char* const* m_values;
};

template<usize N>
u32 frames_of(const char* (&values)[N])
{
    const ScopedCommandLine command_line{ static_cast<int>(N), values };
    return sys::cmdline::flag_u32("--frames", 0);
}

} // namespace

EMBER_TEST(Cmdline, SavesTheArguments)
{
    const char* values[] = { "game", "--frames", "120" };
    const ScopedCommandLine command_line{ array_length(values), values };

    EMBER_CHECK_EQ(sys::cmdline::arg_count(), 3);
    EMBER_CHECK(sys::cmdline::args() == values);
}

EMBER_TEST(Cmdline, Empty)
{
    const ScopedCommandLine command_line{ 0, nullptr };

    EMBER_CHECK_EQ(sys::cmdline::arg_count(), 0);
    EMBER_CHECK(!sys::cmdline::has_flag("--log-file"));
    EMBER_CHECK(sys::cmdline::flag_value("--data-probe") == nullptr);
    EMBER_CHECK_EQ(sys::cmdline::flag_u32("--frames", 9u), 9u);
}

EMBER_TEST(Cmdline, NullArgsCountNothing)
{
    const ScopedCommandLine command_line{ 3, nullptr };

    EMBER_CHECK_EQ(sys::cmdline::arg_count(), 0);
    EMBER_CHECK(!sys::cmdline::has_flag("--log-file"));
}

EMBER_TEST(Cmdline, ParsesNumbers)
{
    const char* none[] = { "game" };
    const char* frames[] = { "game", "--frames", "120" };
    const char* dangling[] = { "game", "--frames" };
    const char* other[] = { "game", "--fullscreen", "--frames", "7" };
    const char* unnamed[] = { "--frames", "300" }; // PCSX2 -gameargs: no program name
    const char* dangling_unnamed[] = { "--frames" };
    const char* twice[] = { "--frames", "1", "--frames", "2" };
    const char* not_a_number[] = { "--frames", "many" };

    EMBER_CHECK_EQ(frames_of(none), 0u);
    EMBER_CHECK_EQ(frames_of(frames), 120u);
    EMBER_CHECK_EQ(frames_of(dangling), 0u);
    EMBER_CHECK_EQ(frames_of(other), 7u);
    EMBER_CHECK_EQ(frames_of(unnamed), 300u);
    EMBER_CHECK_EQ(frames_of(dangling_unnamed), 0u);
    EMBER_CHECK_EQ(frames_of(twice), 2u);
    EMBER_CHECK_EQ(frames_of(not_a_number), 0u);

    const ScopedCommandLine command_line{ array_length(dangling), dangling };
    EMBER_CHECK_EQ(sys::cmdline::flag_u32("--frames", 64u), 64u);
    EMBER_CHECK_EQ(sys::cmdline::flag_u32("--seed", 1u), 1u);
}

EMBER_TEST(Cmdline, ParsesFlagsAndValues)
{
    const char* unnamed[] = { "--data-probe", "EMBER.TXT", "--log-file" }; // PCSX2 -gameargs
    const char* twice[] = { "game", "--data-probe", "a", "--data-probe", "b" };
    const char* dangling[] = { "game", "--data-probe" };

    {
        const ScopedCommandLine command_line{ array_length(unnamed), unnamed };
        EMBER_CHECK(sys::cmdline::has_flag("--log-file"));
        EMBER_CHECK(sys::cmdline::has_flag("--data-probe"));
        EMBER_CHECK(std::strcmp(sys::cmdline::flag_value("--data-probe"), "EMBER.TXT") == 0);
        EMBER_CHECK(sys::cmdline::flag_value("--log-file") == nullptr);
    }

    {
        const ScopedCommandLine command_line{ array_length(twice), twice };
        EMBER_CHECK(!sys::cmdline::has_flag("--log-file"));
        EMBER_CHECK(std::strcmp(sys::cmdline::flag_value("--data-probe"), "b") == 0);
    }

    {
        const ScopedCommandLine command_line{ array_length(dangling), dangling };
        EMBER_CHECK(sys::cmdline::has_flag("--data-probe"));
        EMBER_CHECK(sys::cmdline::flag_value("--data-probe") == nullptr);
    }
}
