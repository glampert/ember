# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: hello-triangle: the game framework's first sample. One main.cpp, no platform code:
#        the same source draws a VU1 triangle on PS2 and a Vulkan one on PC.
# ================================================================================================

ember_add_game_executable(hello-triangle SOURCES main.cpp)
