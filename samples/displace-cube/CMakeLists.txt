# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: displace-cube: a cube whose faces' height maps VU1 moves out along their normals, with the
#        relief the points leave out lit through palettes (R6, D-66), and its smoketest references
#        per platform. The colour and normal maps are bump-cube's sources, cooked here again.
# ================================================================================================

ember_add_game_executable(displace-cube SOURCES main.cpp IRX_MODULES ps2kbd)

# bump-cube's two materials and this sample's height maps, cooked into one package (D-71).
ember_add_package(displace-cube MANIFEST displace-cube.package.json)

ember_add_game_references(displace-cube DIR "${CMAKE_CURRENT_SOURCE_DIR}/references")
