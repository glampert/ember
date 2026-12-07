// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: game_tests.cpp
// Brief: The game framework's pieces that need no window: quit requests and the default config.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/test/test.hpp"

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
