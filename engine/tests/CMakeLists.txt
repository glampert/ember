# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: Engine unit tests: one runner per platform.
#
#   PC:  ctest --preset pc-debug   (or run build/<preset>/bin/ember-unit-tests [filter])
#   PS2: ember-run test build/ps2-debug/bin/ember-unit-tests.elf   (PCSX2)
# ================================================================================================

ember_add_test_executable(ember-unit-tests
    SOURCES
        unit/assets/asset_id_tests.cpp
        unit/assets/asset_manager_tests.cpp
        unit/assets/formats_tests.cpp
        unit/assets/gs_swizzle_tests.cpp
        unit/assets/package_tests.cpp
        unit/assets/read_plan_tests.cpp
        unit/assets/texture_file_tests.cpp
        unit/bits_tests.cpp
        unit/compression/compression_tests.cpp
        unit/containers/array_tests.cpp
        unit/containers/bit_array_tests.cpp
        unit/containers/fixed_string_tests.cpp
        unit/containers/hash_map_tests.cpp
        unit/containers/intrusive_list_tests.cpp
        unit/containers/pool_tests.cpp
        unit/containers/ring_buffer_tests.cpp
        unit/core_tests.cpp
        unit/debug/callstack_tests.cpp
        unit/debug/gpu_decode_tests.cpp
        unit/debug/mips_unwind_tests.cpp
        unit/float_conv_tests.cpp
        unit/game/game_tests.cpp
        unit/gfx/displace_tests.cpp
        unit/gfx/display_list_tests.cpp
        unit/gfx/display_mode_tests.cpp
        unit/gfx/gif_vif_dma_tests.cpp
        unit/gfx/gs_registers_tests.cpp
        unit/gfx/static_lit_tests.cpp
        unit/gfx/vram_tests.cpp
        unit/gfx/vu_programs_tests.cpp
        unit/gfx/vu_tests.cpp
        unit/hash_tests.cpp
        unit/json/document_tests.cpp
        unit/json/reader_tests.cpp
        unit/json/writer_tests.cpp
        unit/log_tests.cpp
        unit/math/color_tests.cpp
        unit/math/geometry_tests.cpp
        unit/math/matrix_tests.cpp
        unit/math/quat_tests.cpp
        unit/math/scalar_tests.cpp
        unit/math/vector_tests.cpp
        unit/math/vu0_tests.cpp
        unit/mem/allocator_tests.cpp
        unit/mem/heap_tests.cpp
        unit/profile/frame_log_tests.cpp
        unit/profile/frame_profiler_tests.cpp
        unit/qword_tests.cpp
        unit/renderer/canvas_tests.cpp
        unit/renderer/cooked_texture_tests.cpp
        unit/renderer/displacement_tests.cpp
        unit/renderer/display_tests.cpp
        unit/renderer/font_tests.cpp
        unit/renderer/frame_stats_tests.cpp
        unit/renderer/image_tests.cpp
        unit/renderer/lighting_tests.cpp
        unit/renderer/palette_lighting_tests.cpp
        unit/renderer/material_tests.cpp
        unit/renderer/scene_tests.cpp
        unit/renderer/static_mesh_builder_tests.cpp
        unit/renderer/texture_lod_tests.cpp
        unit/renderer/texture_tests.cpp
        unit/string_id_tests.cpp
        unit/sys/appender_tests.cpp
        unit/sys/boot_tests.cpp
        unit/sys/cmdline_tests.cpp
        unit/sys/fs/disc_reader_tests.cpp
        unit/sys/fs/memory_card_tests.cpp
        unit/sys/fs/memory_card_tracker_tests.cpp
        unit/sys/fs_tests.cpp
        unit/sys/save/icon_tests.cpp
        unit/sys/save/save_storage_tests.cpp
        unit/sys/save/slot_archive_tests.cpp
        unit/sys/input/decode_tests.cpp
        unit/sys/input/replay_tests.cpp
        unit/sys/interrupt_tests.cpp
        unit/sys/iop_tests.cpp
        unit/sys/thread_tests.cpp
        unit/time/time_tests.cpp
        unit/test_framework_tests.cpp
    # Embedded besides the storage set and never started: the IOP tests check that releasing the
    # boot data ends embedded starts (unit/sys/iop_tests.cpp).
    IRX_MODULES libsd)

# bump-cube's bricks, baked small (unit/renderer/material_tests.cpp): what ember_add_material makes.
set(bricks "${EMBER_ROOT}/samples/bump-cube/assets/Bricks113A")
ember_add_material(ember-unit-tests NAME TestBricks SIZE 128
    COLOR "${bricks}/Bricks113A_1K-JPG_Color.jpg" NORMAL "${bricks}/Bricks113A_1K-JPG_NormalGL.jpg")

# The PC Vulkan layer and backend: pure helpers, then a headless device (skipped without one).
if(EMBER_PC_RENDERER_VK)
    target_sources(ember-unit-tests PRIVATE unit/gfx/vk_tests.cpp unit/renderer/pc_backend_tests.cpp)
    target_link_libraries(ember-unit-tests PRIVATE ember_vma)
endif()

# The asset tests' packages (unit/assets/, engine/tests/data/assets/README.md).
ember_add_package(ember-unit-tests MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/data/assets/a.package.json")
ember_add_package(ember-unit-tests MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/data/assets/b.package.json")
ember_add_package(ember-unit-tests MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/data/assets/textures.package.json")
