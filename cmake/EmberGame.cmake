# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberGame.cmake
# Brief: ember_add_game_executable(): the one way a game (or an Ember sample) builds an executable.
#
#   ember_add_game_executable(<target>
#       SOURCES      <common sources>
#       PS2_SOURCES  <PS2-only sources>          PC_SOURCES  <PC-only sources>
#       VU_PROGRAMS  <*.vusl>                    VU_DEPENDS  <*.vush shared by the programs>
#       IRX_MODULES  <IOP modules to embed, besides EMBER_BOOT_IRX_MODULES>
#       PS2_LIBS     <ps2sdk libs, e.g. mc; never graph/draw/packet2/dma (D-55)>
#       PC_LIBS      <PC link targets>
#       STACK_SIZE   <PS2 main thread stack bytes, default EMBER_MAIN_STACK_SIZE>)
#
# Output: <build>/bin/<target>.elf on PS2, <build>/bin/<target>[.exe] on PC.
# ================================================================================================

include_guard(GLOBAL)

function(ember_add_game_executable target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG ""
        "STACK_SIZE"
        "SOURCES;PS2_SOURCES;PC_SOURCES;VU_PROGRAMS;VU_DEPENDS;IRX_MODULES;PS2_LIBS;PC_LIBS")

    add_executable(${target} ${ARG_SOURCES})
    target_link_libraries(${target} PRIVATE ember::engine ember::warnings)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

    if(EMBER_PLATFORM_PS2)
        set_target_properties(${target} PROPERTIES SUFFIX ".elf")
        if(NOT ARG_STACK_SIZE)
            set(ARG_STACK_SIZE ${EMBER_MAIN_STACK_SIZE})
        endif()
        target_sources(${target} PRIVATE ${ARG_PS2_SOURCES})
        target_link_libraries(${target} PRIVATE ${ARG_PS2_LIBS})
        target_link_options(${target} PRIVATE "-Wl,--defsym=_stack_size=${ARG_STACK_SIZE}")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${EMBER_PS2_LINKFILE}")
        if(ARG_VU_PROGRAMS)
            ember_add_vu_programs(${target} SOURCES ${ARG_VU_PROGRAMS} DEPENDS ${ARG_VU_DEPENDS})
        endif()
        ember_embed_irx(${target} MODULES ${EMBER_BOOT_IRX_MODULES} ${ARG_IRX_MODULES})
    else()
        target_sources(${target} PRIVATE ${ARG_PC_SOURCES})
        target_link_libraries(${target} PRIVATE ${ARG_PC_LIBS})
    endif()
endfunction()
