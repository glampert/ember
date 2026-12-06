# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: ember::engine, the engine static library. Consumers include headers as "ember/engine/...".
# ================================================================================================

add_library(ember_engine STATIC
    assert.cpp
    containers/fixed_string.cpp
    float_conv.cpp
    log.cpp
    math/geometry.cpp
    math/matrix.cpp
    mem/allocator.cpp
    mem/allocator_large.cpp
    mem/allocator_small.cpp
    mem/heap.cpp
    mem/ledger.cpp
    mem/linear_arena.cpp
    profile/frame_profiler.cpp
    string_id.cpp
    game/run.cpp
    json/document.cpp
    json/reader.cpp
    json/writer.cpp
    renderer/renderer.cpp
    test/test.cpp)
add_library(ember::engine ALIAS ember_engine)

target_include_directories(ember_engine PUBLIC "$<BUILD_INTERFACE:${EMBER_INCLUDE_ROOT}>")
target_link_libraries(ember_engine
    PUBLIC ember::build_settings
    PRIVATE ember::warnings)

if(EMBER_PLATFORM_PS2)
    target_sources(ember_engine PRIVATE
        ps2/mem/heap.cpp
        ps2/renderer/backend.cpp
        ps2/sys/interrupt.cpp
        ps2/sys/thread.cpp
        ps2/sys/window.cpp
        ps2/time/time.cpp)
    ember_add_vu_programs(ember_engine SOURCES ps2/renderer/vu1progs/canvas_triangles.vusl)
    target_link_libraries(ember_engine PUBLIC draw graph packet2 dma)
else()
    target_sources(ember_engine PRIVATE
        pc/gfx/vk/context.cpp
        pc/gfx/vk/vulkan_loader.cpp
        pc/mem/heap.cpp
        pc/renderer/backend.cpp
        pc/sys/thread.cpp
        pc/sys/window.cpp
        pc/time/time.cpp)
    ember_add_shaders(ember_engine
        SOURCES pc/renderer/shaders/canvas.vert pc/renderer/shaders/canvas.frag)
    target_link_libraries(ember_engine PRIVATE glfw ember_volk)
endif()
