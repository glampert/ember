# ================================================================================================
# File: engine/CMakeLists.txt
# Brief: ember::engine, the engine static library. Consumers include headers as "ember/engine/...".
# License: MIT OR Apache-2.0
# ================================================================================================

add_library(ember_engine STATIC
    assert.cpp
    log.cpp
    test/test.cpp)
add_library(ember::engine ALIAS ember_engine)

target_include_directories(ember_engine PUBLIC "$<BUILD_INTERFACE:${EMBER_INCLUDE_ROOT}>")
target_link_libraries(ember_engine
    PUBLIC ember::build_settings
    PRIVATE ember::warnings)
