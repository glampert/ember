# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberShaders.cmake
# Brief: ember_add_shaders(): compiles GLSL shaders to SPIR-V for the PC Vulkan backend.
#
#   ember_add_shaders(<target> SOURCES renderer/vk/shaders/a.vert renderer/vk/shaders/a.frag
#                     INCLUDES renderer/vk/shaders/shared.glsl)
#
# Does nothing unless the PC renderer is Vulkan (EMBER_PC_RENDERER_VK).
#
# Per shader:  glslc --target-env=vulkan1.2 -O -Werror -mfmt=num -o <bin>/shaders/a.vert.spv.inc a.vert
# The output is the SPIR-V words as a comma-separated list; embed it in C++ with
#   constexpr u32 kShader[] = {
#   #include "shaders/a.vert.spv.inc"
#   };
# glslc comes from shaderc (Homebrew: brew install shaderc) or the Vulkan SDK.
# ================================================================================================

include_guard(GLOBAL)

function(ember_add_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES;INCLUDES")
    if(NOT EMBER_PC_RENDERER_VK)
        return()
    endif()

    find_program(EMBER_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)

    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")

    # Files the shaders #include (GL_GOOGLE_include_directive, found beside the source): every
    # shader is rebuilt when one changes.
    set(includes "")
    foreach(inc IN LISTS ARG_INCLUDES)
        get_filename_component(inc_abs "${inc}" ABSOLUTE)
        list(APPEND includes "${inc_abs}")
    endforeach()

    foreach(src IN LISTS ARG_SOURCES)
        get_filename_component(src_abs "${src}" ABSOLUTE)
        get_filename_component(name "${src}" NAME)
        set(output "${out_dir}/${name}.spv.inc")

        add_custom_command(
            OUTPUT "${output}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${out_dir}"
            COMMAND "${EMBER_GLSLC}" --target-env=vulkan1.2 -O -Werror -mfmt=num -o "${output}" "${src_abs}"
            DEPENDS "${src_abs}" ${includes}
            COMMENT "glslc ${name}"
            VERBATIM)
        target_sources(${target} PRIVATE "${output}")
    endforeach()

    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endfunction()
