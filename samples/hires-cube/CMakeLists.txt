# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: hires-cube: bump-cube's scene over a lit floor, switched live between 480i, 480p, 720p and
#        1080i without a depth buffer (D-72), with its smoketest references per platform. Its
#        materials are bump-cube's, cooked at 256 so one face's maps fit the HD modes' VRAM.
# ================================================================================================

ember_add_game_executable(hires-cube SOURCES main.cpp IRX_MODULES ps2kbd)
ember_add_package(hires-cube MANIFEST hires-cube.package.json)
ember_add_game_references(hires-cube DIR "${CMAKE_CURRENT_SOURCE_DIR}/references")
