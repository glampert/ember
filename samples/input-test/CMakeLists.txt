# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: input-test: both pads and the USB keyboard (samples/input-test/main.cpp). The keyboard's
#        driver is embedded (IRX_MODULES ps2kbd): a game opts into it at build time.
# ================================================================================================

ember_add_game_executable(input-test SOURCES main.cpp IRX_MODULES ps2kbd)
