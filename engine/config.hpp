// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: config.hpp
// Brief: Build configuration checks. The EMBER_* macros are defined by CMake
//        (cmake/EmberOptions.cmake), always to 0 or 1. Test them with #if, never #ifdef:
//        -Wundef turns a misspelled or missing macro into a compile error.
//
//   EMBER_PLATFORM_PS2  EMBER_PLATFORM_PC  EMBER_PLATFORM_WINDOWS  EMBER_PLATFORM_MACOS  EMBER_PLATFORM_LINUX
//   EMBER_PC_RENDERER_VK  (the PC rendering API, D-45: one is 1 on PC, all are 0 on PS2)
//   EMBER_BUILD_DEBUG   EMBER_BUILD_PROFILE  EMBER_BUILD_RELEASE   EMBER_BUILD_LTO
//   EMBER_ENABLE_ASSERTS  EMBER_ENABLE_LOG  EMBER_ENABLE_PROFILER  EMBER_ENABLE_IMGUI
//   EMBER_ENABLE_MEM_TRACKING  EMBER_ENABLE_DEBUG_LINK  EMBER_ENABLE_TESTS  EMBER_ENABLE_ASAN
//   EMBER_ENABLE_EXCEPTION_HANDLER  EMBER_ENABLE_CALLSTACK  EMBER_ENABLE_DEBUG_SCREEN
//   EMBER_ENABLE_GPU_DUMP  (PS2 only, D-51/D-52: on except in Release unless the build overrides
//     them; always 0 on PC)
//
// One numeric setting, also always defined by CMake:
//   EMBER_MEM_ARENA_MB  the general heap's arena cap in MiB (32-255; D-36)
// ================================================================================================
#pragma once

static_assert(EMBER_PLATFORM_PS2 + EMBER_PLATFORM_PC == 1, "define exactly one target platform");
static_assert(EMBER_PLATFORM_PS2 + EMBER_PLATFORM_WINDOWS + EMBER_PLATFORM_MACOS + EMBER_PLATFORM_LINUX == 1,
              "define exactly one OS");
static_assert(EMBER_PC_RENDERER_VK == EMBER_PLATFORM_PC,
              "a PC build selects exactly one rendering API, a PS2 build none");
static_assert(EMBER_BUILD_DEBUG + EMBER_BUILD_PROFILE + EMBER_BUILD_RELEASE == 1,
              "define exactly one build configuration");

static_assert(!(EMBER_BUILD_DEBUG && EMBER_BUILD_LTO), "LTO is for Profile/Release only");
static_assert(!(EMBER_BUILD_PROFILE && EMBER_ENABLE_ASSERTS), "Profile builds have no asserts");

static_assert(EMBER_ENABLE_ASSERTS + EMBER_ENABLE_LOG + EMBER_ENABLE_PROFILER + EMBER_ENABLE_IMGUI +
                      EMBER_ENABLE_MEM_TRACKING + EMBER_ENABLE_DEBUG_LINK + EMBER_ENABLE_TESTS + EMBER_ENABLE_ASAN +
                      EMBER_ENABLE_EXCEPTION_HANDLER + EMBER_ENABLE_CALLSTACK + EMBER_ENABLE_DEBUG_SCREEN +
                      EMBER_ENABLE_GPU_DUMP >=
                  0,
              "every feature macro is defined");

static_assert(!(EMBER_PLATFORM_PS2 && EMBER_ENABLE_ASAN), "ASan is PC only");
static_assert(!(EMBER_PLATFORM_PC && (EMBER_ENABLE_EXCEPTION_HANDLER || EMBER_ENABLE_CALLSTACK ||
                                      EMBER_ENABLE_DEBUG_SCREEN || EMBER_ENABLE_GPU_DUMP)),
              "the exception handler, call stack, debug screen and graphics path dumps are PS2 only");
static_assert(EMBER_MEM_ARENA_MB >= 32 && EMBER_MEM_ARENA_MB <= 255, "EMBER_MEM_ARENA_MB is 32 to 255");

namespace ember
{

#if EMBER_BUILD_DEBUG
constexpr const char* kBuildConfigName = "Debug";
#elif EMBER_BUILD_PROFILE
constexpr const char* kBuildConfigName = "Profile";
#else
constexpr const char* kBuildConfigName = "Release";
#endif

// The platform as a value, for formats that record where they were made (an input recording).
// unsigned char is u8: types.hpp includes this file, not the other way.
enum class Platform : unsigned char
{
    Ps2 = 1,
    Pc = 2,
};

#if EMBER_PLATFORM_PS2
constexpr Platform kPlatform = Platform::Ps2;
#else
constexpr Platform kPlatform = Platform::Pc;
#endif

#if EMBER_PLATFORM_PS2
constexpr const char* kPlatformName = "PS2";
#elif EMBER_PLATFORM_WINDOWS
constexpr const char* kPlatformName = "Windows";
#elif EMBER_PLATFORM_MACOS
constexpr const char* kPlatformName = "macOS";
#else
constexpr const char* kPlatformName = "Linux";
#endif

} // namespace ember
