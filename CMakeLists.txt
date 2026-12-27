# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: Ember Engine, built standalone or as a git submodule of a game
#        (docs/architecture/build.md §4).
#
#   cmake --preset ps2-debug && cmake --build --preset ps2-debug     (see CMakePresets.json)
#
# The checkout directory must be named `ember`: headers are included as "ember/engine/...", with
# the directory containing the checkout as the include root.
# ================================================================================================

cmake_minimum_required(VERSION 3.25)
project(ember VERSION 0.1.0 LANGUAGES C CXX)

get_filename_component(_ember_checkout_name "${CMAKE_CURRENT_SOURCE_DIR}" NAME)
if(NOT _ember_checkout_name STREQUAL "ember")
    message(FATAL_ERROR
        "The Ember checkout directory must be named 'ember' (found '${_ember_checkout_name}'), "
        "because headers are included as \"ember/engine/...\". Rename the directory or the submodule path.")
endif()

# Global (cache) so the ember_* CMake functions see them when a game calls them from its own scope.
set(EMBER_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "Ember checkout")
get_filename_component(_ember_include_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(EMBER_INCLUDE_ROOT "${_ember_include_root}" CACHE INTERNAL "Directory containing the Ember checkout")

list(APPEND CMAKE_MODULE_PATH "${EMBER_ROOT}/cmake")
include(EmberOptions)
include(EmberWarnings)
include(EmberVu)
include(EmberShaders)
include(EmberTex)
include(EmberSplash)
include(EmberFont)
include(EmberCook)
include(EmberIrx)
include(EmberGame)
include(EmberTests)

foreach(_var EMBER_PLATFORM_PS2 EMBER_PLATFORM_PC EMBER_PLATFORM_WINDOWS EMBER_PLATFORM_MACOS EMBER_PLATFORM_LINUX
             EMBER_PC_RENDERER_VK EMBER_PS2_LINKFILE)
    set(${_var} "${${_var}}" CACHE INTERNAL "")
endforeach()

# ---- Third-party ---------------------------------------------------------------------------------

if(EMBER_PLATFORM_PC AND NOT TARGET glfw)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory("${EMBER_ROOT}/external/glfw" "${CMAKE_BINARY_DIR}/external/glfw" EXCLUDE_FROM_ALL SYSTEM)
endif()

# volk loads Vulkan at runtime (no link against a Vulkan SDK); the headers come from the
# Vulkan-Headers submodule. Built without Ember's warning set.
if(EMBER_PC_RENDERER_VK AND NOT TARGET ember_volk)
    add_library(ember_volk STATIC "${EMBER_ROOT}/external/volk/volk.c")
    target_include_directories(ember_volk SYSTEM PUBLIC
        "${EMBER_ROOT}/external/volk"
        "${EMBER_ROOT}/external/Vulkan-Headers/include")
    target_compile_definitions(ember_volk PUBLIC VK_NO_PROTOTYPES)
    target_link_libraries(ember_volk PUBLIC ${CMAKE_DL_LIBS})
endif()

# VulkanMemoryAllocator: one translation unit (engine/pc/gfx/vk/vma.cpp) built without Ember's
# warning set, as volk is. Vulkan functions come from volk (vmaImportVulkanFunctionsFromVolk), so
# VMA neither links nor looks up Vulkan itself. Its CPU-side allocations stay on the process
# allocator, like glfw's, MoltenVK's and the loader's (engine/pc/mem/heap.cpp, D-57).
if(EMBER_PC_RENDERER_VK AND NOT TARGET ember_vma)
    add_library(ember_vma STATIC "${EMBER_ROOT}/engine/pc/gfx/vk/vma.cpp")
    target_include_directories(ember_vma SYSTEM PUBLIC "${EMBER_ROOT}/external/VulkanMemoryAllocator/include")
    target_include_directories(ember_vma PRIVATE "${EMBER_INCLUDE_ROOT}")
    target_compile_definitions(ember_vma PUBLIC VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=0)
    target_link_libraries(ember_vma PUBLIC ember_volk PRIVATE ember::build_settings)
endif()

# miniz: raw deflate/inflate and CRC-32, behind engine/compression/ (the only code that includes
# it). Its configuration header (engine/compression/miniz_config/miniz_export.h) stands in for the
# one miniz's own CMake build generates, so the library and its users agree on the struct layouts.
# Built with Ember's build settings (-G0, optimization, sanitizers) but not its warning set.
if(NOT TARGET ember_miniz)
    add_library(ember_miniz STATIC
        "${EMBER_ROOT}/external/miniz/miniz.c"
        "${EMBER_ROOT}/external/miniz/miniz_tdef.c"
        "${EMBER_ROOT}/external/miniz/miniz_tinfl.c")
    target_include_directories(ember_miniz SYSTEM PUBLIC
        "${EMBER_ROOT}/engine/compression/miniz_config"
        "${EMBER_ROOT}/external/miniz")
    target_link_libraries(ember_miniz PRIVATE ember::build_settings)
endif()

# ---- Engine, tests, samples ----------------------------------------------------------------------

add_subdirectory(engine)

if(EMBER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(engine/tests)
endif()

if(EMBER_BUILD_SAMPLES)
    add_subdirectory(samples)
endif()
