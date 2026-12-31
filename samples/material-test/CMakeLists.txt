# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: material-test: bump-cube's three materials as ember-tex bakes them (R4, D-64), each colour
#        map and normal map drawn at 1:1 and checked against the baked data.
# ================================================================================================

ember_add_game_executable(material-test SOURCES main.cpp)

# bump-cube's materials, cooked from its assets (D-71).
ember_add_package(material-test MANIFEST material-test.package.json)
