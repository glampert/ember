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
#
#   ember_add_game_references(<target> DIR <dir>)
#
# A game's smoketest references (game::Smoketest, D-65): <dir>/ps2/*.png or <dir>/pc/*.png, for
# the platform being built, copied to <build>/bin/references/<target>/, which the game reads as
# data/references/<target>/ (data/ is the executable's folder; ember-run brings the folder into a
# PCSX2 run's). Blessing new ones (`ember-run --bless <dir>/<platform>`) is picked up by the next
# build.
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

function(ember_add_game_references target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "DIR" "")
    if(NOT ARG_DIR)
        message(FATAL_ERROR "ember_add_game_references(${target}): DIR is required")
    endif()

    if(EMBER_PLATFORM_PS2)
        set(platform ps2)
    else()
        set(platform pc)
    endif()

    # CONFIGURE_DEPENDS: a reference blessed or removed later reconfigures, so the copy follows.
    file(GLOB references CONFIGURE_DEPENDS "${ARG_DIR}/${platform}/*.png")
    set(destination "${CMAKE_BINARY_DIR}/bin/references/${target}")
    set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${target}-references.stamp")

    set(copy_command "")
    if(references)
        set(copy_command COMMAND "${CMAKE_COMMAND}" -E copy ${references} "${destination}")
    endif()

    add_custom_command(OUTPUT "${stamp}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${destination}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${destination}"
        ${copy_command}
        COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS ${references}
        COMMENT "Copying ${target}'s ${platform} smoketest references"
        VERBATIM)
    add_custom_target(${target}_references DEPENDS "${stamp}")
    add_dependencies(${target} ${target}_references)
endfunction()
