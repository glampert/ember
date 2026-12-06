# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberTests.cmake
# Brief: ember_add_test_executable(): a unit-test runner for host and target.
#
#   ember_add_test_executable(<target> SOURCES <test sources>
#                             [IRX_MODULES <IOP modules to embed, besides EMBER_BOOT_IRX_MODULES>])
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
        ember_embed_irx(${target} MODULES ${EMBER_BOOT_IRX_MODULES} ${ARG_IRX_MODULES})
    else()
        add_test(NAME ${target} COMMAND ${target})
        set_tests_properties(${target} PROPERTIES
            PASS_REGULAR_EXPRESSION "EMBER_TESTS_DONE passed=[1-9][0-9]* failed=0")
        if(EMBER_COVERAGE)
            ember_add_coverage_target(${target})
        endif()
    endif()
endfunction()

# The `coverage` target (EMBER_COVERAGE builds): runs <target> and reports core's line coverage
# against EMBER_COVERAGE_THRESHOLD (EmberCoverage.cmake). Output in build/<preset>/coverage/.
set(EMBER_COVERAGE_THRESHOLD 90 CACHE STRING "Minimum line coverage of core, in percent (M1 gate)")

function(ember_add_coverage_target target)
    # llvm-cov must match the compiler's LLVM version: Xcode's on Apple, else a versioned name.
    if(APPLE)
        foreach(tool llvm-cov llvm-profdata)
            execute_process(COMMAND xcrun -f ${tool} OUTPUT_VARIABLE _path
                            OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
            string(TOUPPER "${tool}" _var)
            string(REPLACE "-" "_" _var "EMBER_${_var}")
            set(${_var} "${_path}")
        endforeach()
    else()
        string(REGEX MATCH "^[0-9]+" _major "${CMAKE_CXX_COMPILER_VERSION}")
        find_program(EMBER_LLVM_COV NAMES llvm-cov-${_major} llvm-cov REQUIRED)
        find_program(EMBER_LLVM_PROFDATA NAMES llvm-profdata-${_major} llvm-profdata REQUIRED)
    endif()
    add_custom_target(coverage
        COMMAND "${CMAKE_COMMAND}"
            "-DTEST_EXE=$<TARGET_FILE:${target}>"
            "-DOUT_DIR=${CMAKE_BINARY_DIR}/coverage"
            "-DLLVM_COV=${EMBER_LLVM_COV}"
            "-DLLVM_PROFDATA=${EMBER_LLVM_PROFDATA}"
            "-DENGINE_DIR=${EMBER_ROOT}/engine"
            "-DTHRESHOLD=${EMBER_COVERAGE_THRESHOLD}"
            -P "${EMBER_ROOT}/cmake/EmberCoverage.cmake"
        DEPENDS ${target}
        USES_TERMINAL
        COMMENT "Line coverage of core by ${target}")
endfunction()
