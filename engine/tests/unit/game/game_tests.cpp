// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: game_tests.cpp
// Brief: The game framework's pieces that need no window: quit requests and --frames parsing.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;

namespace
{

class TestGame final : public game::Game
{
public:
    void update(const game::FrameInfo& /*frame*/) override {}
    void render(renderer::Renderer& /*renderer*/) override {}
};

} // namespace

EMBER_TEST(Game, QuitRequest)
{
    TestGame game;
    EMBER_CHECK(!game.quit_requested());

    game.request_quit();
    EMBER_CHECK(game.quit_requested());
}

EMBER_TEST(Game, DefaultConfig)
{
    const TestGame game;
    const game::Config config = game.config();

    EMBER_CHECK_EQ(config.width, 640u);
    EMBER_CHECK_EQ(config.height, 448u);
    EMBER_CHECK(config.title != nullptr);
}

EMBER_TEST(Game, ParsesMaxFrames)
{
    const char* none[] = { "game" };
    const char* frames[] = { "game", "--frames", "120" };
    const char* dangling[] = { "game", "--frames" };
    const char* other[] = { "game", "--fullscreen", "--frames", "7" };
    const char* unnamed[] = { "--frames", "300" }; // PCSX2 -gameargs: no program name
    const char* dangling_unnamed[] = { "--frames" };

    EMBER_CHECK_EQ(game::detail::parse_max_frames(0, nullptr), 0u);
    EMBER_CHECK_EQ(game::detail::parse_max_frames(array_length(none), none), 0u);
    EMBER_CHECK_EQ(game::detail::parse_max_frames(array_length(frames), frames), 120u);
    EMBER_CHECK_EQ(game::detail::parse_max_frames(array_length(dangling), dangling), 0u);
    EMBER_CHECK_EQ(game::detail::parse_max_frames(array_length(other), other), 7u);
    EMBER_CHECK_EQ(game::detail::parse_max_frames(array_length(unnamed), unnamed), 300u);
    EMBER_CHECK_EQ(game::detail::parse_max_frames(array_length(dangling_unnamed), dangling_unnamed), 0u);
}

EMBER_TEST(Game, ParsesFlagsAndValues)
{
    const char* unnamed[] = { "--data-probe", "EMBER.TXT", "--log-file" }; // PCSX2 -gameargs
    const char* twice[] = { "game", "--data-probe", "a", "--data-probe", "b" };
    const char* dangling[] = { "game", "--data-probe" };

    EMBER_CHECK(game::detail::has_flag(array_length(unnamed), unnamed, "--log-file"));
    EMBER_CHECK(!game::detail::has_flag(array_length(twice), twice, "--log-file"));
    EMBER_CHECK(!game::detail::has_flag(0, nullptr, "--log-file"));

    EMBER_CHECK(std::strcmp(game::detail::flag_value(array_length(unnamed), unnamed, "--data-probe"), "EMBER.TXT") ==
                0);
    EMBER_CHECK(std::strcmp(game::detail::flag_value(array_length(twice), twice, "--data-probe"), "b") == 0);
    EMBER_CHECK(game::detail::flag_value(array_length(dangling), dangling, "--data-probe") == nullptr);
    EMBER_CHECK(game::detail::flag_value(array_length(unnamed), unnamed, "--log-file") == nullptr);
    EMBER_CHECK(game::detail::flag_value(0, nullptr, "--data-probe") == nullptr);
}
