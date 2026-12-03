# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberTests.cmake
# Brief: ember_add_test_executable(): a unit-test runner for host and target.
#
#   ember_add_test_executable(<target> SOURCES <test sources> [IRX_MODULES <IOP modules to embed>])
#
# Test sources are compiled straight into the executable (not a static library), so the linker
# can't drop the static EMBER_TEST registrations. The runner's main() comes from
# engine/test/test_main.cpp. On PC the executable is registered with CTest; on PS2 it runs in
# PCSX2 through ember-run (tools/crates/ember-run).
# ================================================================================================

include_guard(GLOBAL)

function(ember_add_test_executable target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES;IRX_MODULES")
    add_executable(${target} ${ARG_SOURCES} "${EMBER_ROOT}/engine/test/test_main.cpp")
    target_link_libraries(${target} PRIVATE ember::engine ember::warnings)
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    if(EMBER_PLATFORM_PS2)
        set_target_properties(${target} PROPERTIES SUFFIX ".elf")
        target_link_options(${target} PRIVATE "-Wl,--defsym=_stack_size=${EMBER_MAIN_STACK_SIZE}")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${EMBER_PS2_LINKFILE}")
        if(ARG_IRX_MODULES)
            ember_embed_irx(${target} MODULES ${ARG_IRX_MODULES})
        endif()
    else()
        add_test(NAME ${target} COMMAND ${target})
        set_tests_properties(${target} PROPERTIES
            PASS_REGULAR_EXPRESSION "EMBER_TESTS_DONE passed=[1-9][0-9]* failed=0")
    endif()
endfunction()
