# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: toolchains/ps2-ee.cmake
# Brief: CMake toolchain for the PS2 Emotion Engine (mips64r5900el-ps2-elf, ps2dev GCC).
#
# Usage: cmake --preset ps2-debug        (the ps2-* presets set this file)
#        -DCMAKE_TOOLCHAIN_FILE=external/ember/cmake/toolchains/ps2-ee.cmake   (a game using Ember)
#
# Requires the PS2DEV environment variable (PS2SDK defaults to $PS2DEV/ps2sdk). The paths are
# cached on first configure, so later re-configures and try_compile() runs work without them.
# This replaces ps2sdk's samples/ps2dev.cmake, which relies on the removed CMakeForceCompiler.
# ================================================================================================

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR mips64r5900el)

if(NOT PS2DEV)
    if(DEFINED ENV{PS2DEV})
        set(PS2DEV "$ENV{PS2DEV}" CACHE PATH "ps2dev toolchain root")
    else()
        message(FATAL_ERROR "PS2DEV is not set. Export PS2DEV (e.g. in ~/.zshenv) or pass -DPS2DEV=<path>.")
    endif()
endif()
if(NOT PS2SDK)
    if(DEFINED ENV{PS2SDK})
        set(PS2SDK "$ENV{PS2SDK}" CACHE PATH "ps2sdk root")
    else()
        set(PS2SDK "${PS2DEV}/ps2sdk" CACHE PATH "ps2sdk root")
    endif()
endif()

# try_compile() projects re-read this file in a fresh scope; forward the cached paths to them.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES PS2DEV PS2SDK)

set(CMAKE_C_COMPILER   "${PS2DEV}/ee/bin/mips64r5900el-ps2-elf-gcc")
set(CMAKE_CXX_COMPILER "${PS2DEV}/ee/bin/mips64r5900el-ps2-elf-g++")
# gcc-ar/gcc-ranlib load the LTO plugin, so archives of -flto objects get a symbol index.
set(CMAKE_AR           "${PS2DEV}/ee/bin/mips64r5900el-ps2-elf-gcc-ar" CACHE FILEPATH "")
set(CMAKE_RANLIB       "${PS2DEV}/ee/bin/mips64r5900el-ps2-elf-gcc-ranlib" CACHE FILEPATH "")
set(CMAKE_STRIP        "${PS2DEV}/ee/bin/mips64r5900el-ps2-elf-strip" CACHE FILEPATH "")

# Compiler checks build a static library instead of linking: a bare link needs Ember's linkfile.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_FIND_ROOT_PATH "${PS2DEV}/ee" "${PS2SDK}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Read by cmake/EmberOptions.cmake to select the PS2 platform.
set(EMBER_TARGET_PS2 TRUE)
