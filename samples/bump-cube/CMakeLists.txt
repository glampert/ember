# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: bump-cube: a cube lit per texel through palettes lit every frame (R5, the M3 gate scene,
#        D-65), with its smoketest references per platform.
# ================================================================================================

ember_add_game_executable(bump-cube SOURCES main.cpp IRX_MODULES ps2kbd)

# The materials, cooked from ambientCG's maps in assets/ (D-71).
ember_add_package(bump-cube MANIFEST bump-cube.package.json)

ember_add_game_references(bump-cube DIR "${CMAKE_CURRENT_SOURCE_DIR}/references")
