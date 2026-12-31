# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: ember::engine, the engine static library. Consumers include headers as "ember/engine/...".
# ================================================================================================

add_library(ember_engine STATIC
    assert.cpp
    assets/asset_manager.cpp
    assets/decode/gs_swizzle.cpp
    assets/file_header.cpp
    assets/package.cpp
    assets/read_plan.cpp
    assets/surface_files.cpp
    assets/texture_file.cpp
    compression/compression.cpp
    containers/fixed_string.cpp
    debug/gpu_decode.cpp
    debug/mips_unwind.cpp
    float_conv.cpp
    log.cpp
    math/geometry.cpp
    math/matrix.cpp
    # Host-safe PS2 graphics code, built everywhere for the unit tests.
    ps2/gfx/dma/display_list.cpp
    ps2/gfx/vu/displace.cpp
    ps2/gfx/vu/frame_constants.cpp
    ps2/gfx/vu/program_manager.cpp
    ps2/gfx/vu/static_lit.cpp
    ps2/gfx/vram/allocator.cpp
    ps2/gfx/vram/texture_cache.cpp
    ps2/gfx/vram/use_plan.cpp
    mem/allocator.cpp
    mem/allocator_large.cpp
    mem/allocator_small.cpp
    mem/heap.cpp
    mem/ledger.cpp
    mem/linear_arena.cpp
    profile/frame_log.cpp
    profile/frame_profiler.cpp
    string_id.cpp
    sys/appender.cpp
    sys/background_writer.cpp
    sys/boot.cpp
    sys/cmdline.cpp
    sys/fs/async_reader.cpp
    sys/fs/disc_reader.cpp
    sys/fs/file.cpp
    sys/fs/file_target.cpp
    sys/fs/log_file.cpp
    sys/fs/memory_card_tracker.cpp
    sys/input/input.cpp
    sys/input/replay.cpp
    sys/fs/path.cpp
    sys/save/icon.cpp
    sys/save/slot_archive.cpp
    sys/save/storage.cpp
    game/run.cpp
    game/smoketest.cpp
    json/document.cpp
    json/reader.cpp
    json/writer.cpp
    renderer/displacement.cpp
    renderer/display.cpp
    renderer/image.cpp
    renderer/frame_stats.cpp
    renderer/lighting.cpp
    renderer/palette_lighting.cpp
    renderer/renderer.cpp
    renderer/static_mesh_builder.cpp
    renderer/render_assets.cpp
    renderer/texture_lod.cpp
    test/test.cpp)
add_library(ember::engine ALIAS ember_engine)

target_include_directories(ember_engine PUBLIC "$<BUILD_INTERFACE:${EMBER_INCLUDE_ROOT}>")
target_link_libraries(ember_engine
    PUBLIC ember::build_settings
    PRIVATE ember::warnings ember_miniz)

# The boot splash Backend::init draws when the game names none (D-56), on both platforms (D-57).
ember_add_splash_image(ember_engine NAME Ember IMAGE "${EMBER_ROOT}/docs/images/ember-engine-logo.png" PUBLIC)
# The debug font (D-62): Terminus 16 Bold, SIL OFL 1.1 (assets/fonts/terminus/OFL.TXT), baked with a
# shadow. The baked copy is a Modified Version under the OFL, so it is named DebugFont, not Terminus.
ember_add_font(ember_engine NAME DebugFont FONT "${EMBER_ROOT}/assets/fonts/terminus/ter-u16b.bdf" SHADOW PUBLIC)

if(EMBER_PLATFORM_PS2)
    target_sources(ember_engine PRIVATE
        ps2/gfx/dma/channel.cpp
        ps2/gfx/dma/frames.cpp
        ps2/gfx/gs/device.cpp
        ps2/gfx/reset.cpp
        ps2/gfx/vu/programs.cpp
        ps2/mem/heap.cpp
        ps2/renderer/backend.cpp
        ps2/sys/boot.cpp
        ps2/sys/fs/cdvd.cpp
        ps2/sys/fs/data_root.cpp
        ps2/sys/fs/memory_card.cpp
        ps2/sys/fs/native.cpp
        ps2/sys/input/keyboard.cpp
        ps2/sys/input/pads.cpp
        ps2/sys/interrupt.cpp
        ps2/sys/iop/module_manager.cpp
        ps2/sys/sync.cpp
        ps2/sys/thread.cpp
        ps2/sys/window.cpp
        ps2/time/time.cpp)
    # The engine's VU1 programs and the clipper library (engine/ps2/gfx/vu/programs.cpp). PUBLIC: the
    # unit tests read their layouts.
    ember_add_vu_programs(ember_engine PUBLIC
        SOURCES
            ps2/gfx/vu1progs/canvas_triangles.vusl
            ps2/gfx/vu1progs/clipper.vusl
            ps2/gfx/vu1progs/displace.vusl
            ps2/gfx/vu1progs/passthrough.vusl
            ps2/gfx/vu1progs/static_lit.vusl
        DEPENDS
            ps2/gfx/vu1progs/clipper.vush
            ps2/gfx/vu1progs/lit_draw.vush
            ps2/gfx/vu1progs/vu_memory.vush
            ps2/gfx/vu1progs/windows.vush)
    target_link_libraries(ember_engine PUBLIC fileXio cdvd mc pad kbd patches)

    # The debug features (D-51), each under its switch: what is off is not compiled at all.
    if(EMBER_ENABLE_EXCEPTION_HANDLER OR EMBER_ENABLE_CALLSTACK OR EMBER_ENABLE_DEBUG_SCREEN)
        target_sources(ember_engine PRIVATE ps2/debug/crash_report.cpp)
    endif()
    if(EMBER_ENABLE_CALLSTACK)
        target_sources(ember_engine PRIVATE ps2/debug/callstack.cpp)
    endif()
    if(EMBER_ENABLE_DEBUG_SCREEN)
        target_sources(ember_engine PRIVATE ps2/debug/font.cpp ps2/debug/screen.cpp)
    endif()
    if(EMBER_ENABLE_GPU_DUMP)
        target_sources(ember_engine PRIVATE ps2/debug/gpu.cpp)
    endif()
    if(EMBER_ENABLE_EXCEPTION_HANDLER)
        # libeedebug replaces the EE's level 1 exception vectors (ps2/debug/crash_report.cpp).
        target_link_libraries(ember_engine PUBLIC eedebug)
    endif()
else()
    target_sources(ember_engine PRIVATE
        pc/mem/heap.cpp
        pc/sys/boot.cpp
        pc/sys/fs/memory_card.cpp
        pc/sys/fs/native.cpp
        pc/sys/input/keyboard.cpp
        pc/sys/input/pads.cpp
        pc/sys/thread.cpp
        pc/sys/window.cpp
        pc/time/time.cpp)
    target_link_libraries(ember_engine PRIVATE glfw)

    # One PC rendering API per build (D-45); its code lives in pc/gfx/<api>/ and pc/renderer/<api>/.
    if(EMBER_PC_RENDERER_VK)
        target_sources(ember_engine PRIVATE
            pc/gfx/vk/buffer.cpp
            pc/gfx/vk/check.cpp
            pc/gfx/vk/deletion_queue.cpp
            pc/gfx/vk/device.cpp
            pc/gfx/vk/frame.cpp
            pc/gfx/vk/image.cpp
            pc/gfx/vk/pipeline.cpp
            pc/gfx/vk/swapchain.cpp
            pc/gfx/vk/upload.cpp
            pc/gfx/vk/vulkan_loader.cpp
            pc/renderer/vk/backend.cpp)
        ember_add_shaders(ember_engine
            SOURCES
                pc/renderer/vk/shaders/canvas.vert
                pc/renderer/vk/shaders/canvas.frag
                pc/renderer/vk/shaders/sprite.vert
                pc/renderer/vk/shaders/sprite.frag
                pc/renderer/vk/shaders/present.vert
                pc/renderer/vk/shaders/present.frag
                pc/renderer/vk/shaders/static_mesh.vert
                pc/renderer/vk/shaders/static_mesh.frag
                pc/renderer/vk/shaders/displaced.vert
            INCLUDES
                pc/renderer/vk/shaders/lighting.glsl
                pc/renderer/vk/shaders/texel.glsl)
        target_link_libraries(ember_engine PRIVATE ember_volk ember_vma)
    else()
        message(FATAL_ERROR "No PC rendering API selected (EMBER_PC_RENDERER_*)")
    endif()
endif()
