# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberOptions.cmake
# Brief: Platform and build-configuration selection, and the ember::build_settings interface
#        target that carries Ember's language flags and EMBER_* defines to every consumer.
#
# Every EMBER_* define is always 0 or 1 (code tests them with #if; -Wundef catches typos).
# Build configurations: CMAKE_BUILD_TYPE = Debug | Profile | Release, plus EMBER_LTO.
# See docs/architecture/build.md for the meaning of each configuration.
# ================================================================================================

include_guard(GLOBAL)

# ---- Platform --------------------------------------------------------------------------------

if(EMBER_TARGET_PS2)
    set(EMBER_PLATFORM_PS2 1)
    set(EMBER_PLATFORM_PC 0)
else()
    set(EMBER_PLATFORM_PS2 0)
    set(EMBER_PLATFORM_PC 1)
endif()

set(EMBER_PLATFORM_WINDOWS 0)
set(EMBER_PLATFORM_MACOS 0)
set(EMBER_PLATFORM_LINUX 0)
if(EMBER_PLATFORM_PC)
    if(WIN32)
        set(EMBER_PLATFORM_WINDOWS 1)
    elseif(APPLE)
        set(EMBER_PLATFORM_MACOS 1)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(EMBER_PLATFORM_LINUX 1)
    else()
        message(FATAL_ERROR "Unsupported PC platform: ${CMAKE_SYSTEM_NAME}")
    endif()
endif()

# The PC rendering API (D-45): exactly one EMBER_PC_RENDERER_* is 1 on PC, all are 0 on PS2. Its
# code lives in engine/pc/gfx/<api>/ and engine/pc/renderer/<api>/. Vulkan is the only one so far.
set(EMBER_PC_RENDERER_VK ${EMBER_PLATFORM_PC})

# ---- Build configuration ---------------------------------------------------------------------

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Debug, Profile or Release" FORCE)
endif()
set(_ember_configs Debug Profile Release)
if(NOT CMAKE_BUILD_TYPE IN_LIST _ember_configs)
    message(FATAL_ERROR "CMAKE_BUILD_TYPE must be one of: ${_ember_configs} (got '${CMAKE_BUILD_TYPE}')")
endif()

option(EMBER_LTO "Link-time optimization (Profile/Release)" OFF)
option(EMBER_SANITIZE "PC only: AddressSanitizer + UndefinedBehaviorSanitizer at -O1" OFF)
option(EMBER_COVERAGE "PC only, Clang: source-based coverage of the unit tests (target `coverage`)" OFF)
option(EMBER_BUILD_TESTS "Build the engine unit tests" ${PROJECT_IS_TOP_LEVEL})
option(EMBER_BUILD_SAMPLES "Build the samples" ${PROJECT_IS_TOP_LEVEL})
set(EMBER_MAIN_STACK_SIZE 262144 CACHE STRING "Default PS2 main thread stack size in bytes")
# The general heap's arena cap in MiB (engine/mem/allocator.hpp). PS2: 32 (retail RAM); raise it for
# an emulated 128 MB devkit (PCSX2 ExtraMemory). PC: the arena enter_main() reserves.
if(EMBER_PLATFORM_PS2)
    set(_ember_default_arena_mb 32)
else()
    set(_ember_default_arena_mb 128)
endif()
set(EMBER_MEM_ARENA_MB ${_ember_default_arena_mb} CACHE STRING "General heap arena cap in MiB (32-255)")
if(EMBER_MEM_ARENA_MB LESS 32 OR EMBER_MEM_ARENA_MB GREATER 255)
    message(FATAL_ERROR "EMBER_MEM_ARENA_MB must be 32 to 255 (got ${EMBER_MEM_ARENA_MB})")
endif()

if(EMBER_LTO AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    message(FATAL_ERROR "EMBER_LTO is only valid for Profile and Release builds")
endif()
if(EMBER_SANITIZE AND EMBER_PLATFORM_PS2)
    message(FATAL_ERROR "EMBER_SANITIZE is PC only")
endif()
if(EMBER_COVERAGE AND (EMBER_PLATFORM_PS2 OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
    message(FATAL_ERROR "EMBER_COVERAGE needs a PC build with Clang")
endif()
if(EMBER_COVERAGE AND (EMBER_SANITIZE OR NOT EMBER_BUILD_TESTS))
    message(FATAL_ERROR "EMBER_COVERAGE needs EMBER_BUILD_TESTS and no EMBER_SANITIZE")
endif()

set(EMBER_BUILD_DEBUG 0)
set(EMBER_BUILD_PROFILE 0)
set(EMBER_BUILD_RELEASE 0)
string(TOUPPER "${CMAKE_BUILD_TYPE}" _ember_config_upper)
set(EMBER_BUILD_${_ember_config_upper} 1)
set(EMBER_BUILD_LTO 0)
if(EMBER_LTO)
    set(EMBER_BUILD_LTO 1)
endif()

# Feature switches per configuration (docs/architecture/build.md §2.1). Profile has no asserts.
if(EMBER_BUILD_DEBUG)
    set(_ember_features ASSERTS=1 LOG=1 PROFILER=1 IMGUI=1 MEM_TRACKING=1 DEBUG_LINK=1)
elseif(EMBER_BUILD_PROFILE)
    set(_ember_features ASSERTS=0 LOG=1 PROFILER=1 IMGUI=1 MEM_TRACKING=0 DEBUG_LINK=1)
else()
    set(_ember_features ASSERTS=0 LOG=0 PROFILER=0 IMGUI=0 MEM_TRACKING=0 DEBUG_LINK=0)
endif()
if(EMBER_SANITIZE)
    list(APPEND _ember_features ASAN=1)
else()
    list(APPEND _ember_features ASAN=0)
endif()
if(EMBER_BUILD_TESTS AND NOT EMBER_BUILD_RELEASE)
    list(APPEND _ember_features TESTS=1)
else()
    list(APPEND _ember_features TESTS=0)
endif()

# The PS2 debug features (engine/debug/, D-51, D-52): the EE exception handler, the call stack
# collector, the debug screen and the graphics path dumps. Each cache variable left empty (undefined) is ON except in Release; an
# application overrides one build-wide, e.g. -DEMBER_DEBUG_SCREEN=OFF, or set(... CACHE STRING "")
# before it adds Ember. Build-wide because the engine library is shared by every executable of
# the build: a define on one executable alone would disagree with the library's copy. PC: all 0.
foreach(_debug_feature EXCEPTION_HANDLER CALLSTACK DEBUG_SCREEN GPU_DUMP)
    set(EMBER_${_debug_feature} "" CACHE STRING "PS2: ON, OFF, or empty for ON except in Release")
    set(_value "${EMBER_${_debug_feature}}")
    if(_value STREQUAL "")
        if(EMBER_PLATFORM_PS2 AND NOT EMBER_BUILD_RELEASE)
            set(_enabled 1)
        else()
            set(_enabled 0)
        endif()
    elseif(_value STREQUAL "ON")
        if(NOT EMBER_PLATFORM_PS2)
            message(FATAL_ERROR "EMBER_${_debug_feature} is PS2 only")
        endif()
        set(_enabled 1)
    elseif(_value STREQUAL "OFF")
        set(_enabled 0)
    else()
        message(FATAL_ERROR "EMBER_${_debug_feature} must be ON, OFF or empty (got '${_value}')")
    endif()
    list(APPEND _ember_features ${_debug_feature}=${_enabled})
    set(EMBER_ENABLE_${_debug_feature} ${_enabled})
endforeach()

# ---- PS2 SDK paths and tools -----------------------------------------------------------------

if(EMBER_PLATFORM_PS2)
    if(NOT PS2DEV OR NOT PS2SDK)
        message(FATAL_ERROR "PS2 builds must use cmake/toolchains/ps2-ee.cmake")
    endif()
    find_program(EMBER_DVP_AS dvp-as HINTS "${PS2DEV}/dvp/bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(EMBER_PS2_LINKFILE "${EMBER_ROOT}/engine/ps2/linkfile.ld")
endif()

# ---- ember::build_settings -------------------------------------------------------------------

add_library(ember_build_settings INTERFACE)
add_library(ember::build_settings ALIAS ember_build_settings)

target_compile_features(ember_build_settings INTERFACE cxx_std_20)

set(_ember_defines
    EMBER_PLATFORM_PS2=${EMBER_PLATFORM_PS2}
    EMBER_PLATFORM_PC=${EMBER_PLATFORM_PC}
    EMBER_PLATFORM_WINDOWS=${EMBER_PLATFORM_WINDOWS}
    EMBER_PLATFORM_MACOS=${EMBER_PLATFORM_MACOS}
    EMBER_PLATFORM_LINUX=${EMBER_PLATFORM_LINUX}
    EMBER_PC_RENDERER_VK=${EMBER_PC_RENDERER_VK}
    EMBER_BUILD_DEBUG=${EMBER_BUILD_DEBUG}
    EMBER_BUILD_PROFILE=${EMBER_BUILD_PROFILE}
    EMBER_BUILD_RELEASE=${EMBER_BUILD_RELEASE}
    EMBER_BUILD_LTO=${EMBER_BUILD_LTO}
    EMBER_MEM_ARENA_MB=${EMBER_MEM_ARENA_MB})
foreach(_feature IN LISTS _ember_features)
    list(APPEND _ember_defines EMBER_ENABLE_${_feature})
endforeach()
target_compile_definitions(ember_build_settings INTERFACE ${_ember_defines})

set(_ember_cxx_only -fno-exceptions -fno-rtti -fno-threadsafe-statics)
target_compile_options(ember_build_settings INTERFACE
    "$<$<COMPILE_LANGUAGE:CXX>:${_ember_cxx_only}>"
    -fno-strict-aliasing
    -fno-math-errno -fno-trapping-math -fno-signed-zeros
    # The EE never fuses a*b + c; Clang would on arm64. Off, a PC rounds the same operations (D-40).
    -ffp-contract=off
    -ffunction-sections -fdata-sections
    # __FILE__ in asserts and test failures reads "ember/engine/..." instead of an absolute path.
    "-fmacro-prefix-map=${EMBER_INCLUDE_ROOT}/=")

if(EMBER_PLATFORM_PS2)
    target_compile_definitions(ember_build_settings INTERFACE _EE)
    target_compile_options(ember_build_settings INTERFACE -G0)
    target_include_directories(ember_build_settings SYSTEM INTERFACE
        "${PS2SDK}/ee/include" "${PS2SDK}/common/include")
    target_link_directories(ember_build_settings INTERFACE "${PS2SDK}/ee/lib")
    target_link_options(ember_build_settings INTERFACE
        "-T${EMBER_PS2_LINKFILE}" -Wl,-zmax-page-size=128 -Wl,--gc-sections)
    # Debug stays at -O2 on the EE: -O0 is too slow to be useful.
    if(EMBER_BUILD_DEBUG)
        target_compile_options(ember_build_settings INTERFACE -O2 -g)
    elseif(EMBER_BUILD_PROFILE)
        target_compile_options(ember_build_settings INTERFACE -O3 -g)
    else()
        target_compile_options(ember_build_settings INTERFACE -O3)
    endif()
else()
    if(EMBER_SANITIZE)
        target_compile_options(ember_build_settings INTERFACE
            -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined)
        target_link_options(ember_build_settings INTERFACE -fsanitize=address,undefined)
    elseif(EMBER_BUILD_DEBUG)
        target_compile_options(ember_build_settings INTERFACE -O0 -g)
    elseif(EMBER_BUILD_PROFILE)
        target_compile_options(ember_build_settings INTERFACE -O3 -g)
    else()
        target_compile_options(ember_build_settings INTERFACE -O3)
    endif()
    if(EMBER_COVERAGE)
        # No dead stripping here: a function no test calls must stay in the report as uncovered
        # lines, not vanish from it.
        target_compile_options(ember_build_settings INTERFACE -fprofile-instr-generate -fcoverage-mapping)
        target_link_options(ember_build_settings INTERFACE -fprofile-instr-generate)
    elseif(EMBER_PLATFORM_MACOS)
        target_link_options(ember_build_settings INTERFACE -Wl,-dead_strip)
    elseif(EMBER_PLATFORM_LINUX)
        target_link_options(ember_build_settings INTERFACE -Wl,--gc-sections)
    endif()
    if(EMBER_PLATFORM_WINDOWS)
        # The Windows CRT marks standard C functions (fopen, getenv, ...) deprecated in favour of
        # its non-portable _s variants; this is its documented opt-out, not a hidden warning.
        target_compile_definitions(ember_build_settings INTERFACE _CRT_SECURE_NO_WARNINGS)
    endif()
endif()

if(EMBER_LTO)
    target_compile_options(ember_build_settings INTERFACE -flto)
    target_link_options(ember_build_settings INTERFACE -flto)
endif()

message(STATUS "Ember: platform ${EMBER_PLATFORM_PS2}=PS2/${EMBER_PLATFORM_PC}=PC, "
               "config ${CMAKE_BUILD_TYPE}, LTO ${EMBER_BUILD_LTO}, sanitize ${EMBER_SANITIZE}")
