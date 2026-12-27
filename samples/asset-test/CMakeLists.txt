# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: asset-test: a package cooked at build time, mounted, read and checked
#        (samples/asset-test/main.cpp, D-68).
# ================================================================================================

ember_add_game_executable(asset-test SOURCES main.cpp)
ember_add_package(asset-test MANIFEST asset-test.package.json)
