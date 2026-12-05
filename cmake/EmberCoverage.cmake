# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberCoverage.cmake
# Brief: Line coverage of core by the host unit tests (the M1 gate's 90%), in script mode.
#
#   cmake --workflow --preset pc-coverage      (configure, build, then the `coverage` target)
#
# Run by the `coverage` target (ember_add_coverage_target in EmberTests.cmake) as
# `cmake -P EmberCoverage.cmake` with:
#   TEST_EXE       the instrumented unit-test runner (EMBER_COVERAGE=ON)
#   OUT_DIR        where the profiles, the per-file report and the HTML go
#   LLVM_PROFDATA  llvm-profdata and llvm-cov of the compiler's LLVM version
#   LLVM_COV
#   ENGINE_DIR     <root>/engine
#   THRESHOLD      the minimum line coverage of core, in percent
#
# Core is the platform-independent library (core.md) and its host backends: engine/*.cpp|hpp,
# containers, json, math, mem, profile, test, time, pc/mem and pc/time. The game framework,
# renderer, sys and PS2 code are not core. A header only some test includes is measured where it
# is instantiated: a template no test instantiates has no coverage records at all, so it neither
# counts against the figure nor shows in it.
# ================================================================================================

cmake_minimum_required(VERSION 3.25)

foreach(var TEST_EXE OUT_DIR LLVM_PROFDATA LLVM_COV ENGINE_DIR THRESHOLD)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "EmberCoverage.cmake: ${var} is not set")
    endif()
endforeach()

file(REMOVE_RECURSE "${OUT_DIR}")
file(MAKE_DIRECTORY "${OUT_DIR}")

# 1. Run the tests. %p: one profile per process, merged below.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LLVM_PROFILE_FILE=${OUT_DIR}/unit-%p.profraw" "${TEST_EXE}"
    OUTPUT_VARIABLE test_output
    ERROR_VARIABLE test_output
    RESULT_VARIABLE test_result)
if(NOT test_result EQUAL 0 OR NOT test_output MATCHES "EMBER_TESTS_DONE passed=[1-9][0-9]* failed=0")
    message("${test_output}")
    message(FATAL_ERROR "Coverage: the unit tests failed (exit ${test_result}); no report")
endif()
string(REGEX MATCH "EMBER_TESTS_DONE [^\n]*" summary "${test_output}")
message(STATUS "Coverage: ${summary}")

# 2. Merge the raw profiles.
file(GLOB raw_profiles "${OUT_DIR}/*.profraw")
execute_process(
    COMMAND "${LLVM_PROFDATA}" merge -sparse ${raw_profiles} -o "${OUT_DIR}/unit.profdata"
    COMMAND_ERROR_IS_FATAL ANY)

# 3. Restrict the report to core. llvm-cov takes files and directories; the top level of engine/
#    is listed file by file because its subdirectories are not all core.
file(GLOB core_sources "${ENGINE_DIR}/*.cpp" "${ENGINE_DIR}/*.hpp")
foreach(dir containers json math mem profile test time pc/mem pc/time)
    list(APPEND core_sources "${ENGINE_DIR}/${dir}")
endforeach()
set(cov_args "${TEST_EXE}" "-instr-profile=${OUT_DIR}/unit.profdata")

execute_process(
    COMMAND "${LLVM_COV}" report ${cov_args} ${core_sources}
    OUTPUT_FILE "${OUT_DIR}/report.txt"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(
    COMMAND "${LLVM_COV}" show ${cov_args} -format=html "-output-dir=${OUT_DIR}/html"
            -show-line-counts-or-regions ${core_sources}
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(
    COMMAND "${LLVM_COV}" export ${cov_args} -summary-only ${core_sources}
    OUTPUT_VARIABLE summary_json
    COMMAND_ERROR_IS_FATAL ANY)

# 4. Print the per-file table and judge the total.
file(READ "${OUT_DIR}/report.txt" report)
message("${report}")
string(JSON lines_covered GET "${summary_json}" data 0 totals lines covered)
string(JSON lines_count GET "${summary_json}" data 0 totals lines count)
string(JSON lines_percent GET "${summary_json}" data 0 totals lines percent)
message(STATUS "Coverage: core lines ${lines_covered}/${lines_count} (${lines_percent}%), "
               "threshold ${THRESHOLD}%")
message(STATUS "Coverage: per-line HTML in ${OUT_DIR}/html/index.html")
# Integer comparison: covered/count >= THRESHOLD/100.
math(EXPR covered_scaled "${lines_covered} * 100")
math(EXPR required_scaled "${lines_count} * ${THRESHOLD}")
if(lines_count LESS 1 OR covered_scaled LESS required_scaled)
    message(FATAL_ERROR "Coverage: core line coverage is below ${THRESHOLD}%")
endif()
