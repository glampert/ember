# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberFont.cmake
# Brief: ember_add_font(): bakes a bitmap font (BDF or Unifont hex) into a source file at build
#        time (tools/crates/ember-font, engine/renderer/font.hpp, D-62).
#
#   ember_add_font(my-game NAME Spleen8x16 FONT assets/fonts/spleen/spleen-8x16.bdf [SHADOW] [PUBLIC])
#
# Adds <bin>/font/spleen8x16.font.cpp to the target and <bin> to its include path, so the code
# includes "font/spleen8x16.font.hpp" and passes ember::font::kSpleen8x16 to
# Renderer::create_font. Rebaked only when the font or the tool changes. PUBLIC passes the include
# directory on to the target's users. ember-font is built once per build tree with cargo from the
# tools workspace, as ember-splash is (EmberSplash.cmake).
# ================================================================================================

include_guard(GLOBAL)

function(_ember_add_font_tool_target)
    if(TARGET ember_font_tool)
        return()
    endif()
    find_program(EMBER_CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(target_dir "${CMAKE_BINARY_DIR}/tools/ember")
    set(exe "${target_dir}/release/ember-font${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    add_custom_target(ember_font_tool
        COMMAND "${EMBER_CARGO}" build --release --locked --quiet -p ember-font
                --manifest-path "${EMBER_ROOT}/tools/Cargo.toml"
                --target-dir "${target_dir}"
        BYPRODUCTS "${exe}"
        COMMENT "Building ember-font (cargo)"
        VERBATIM USES_TERMINAL)
    set_property(GLOBAL PROPERTY EMBER_FONT_EXE "${exe}")
endfunction()

function(ember_add_font target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "SHADOW;PUBLIC" "NAME;FONT" "")
    if(NOT ARG_NAME OR NOT ARG_FONT)
        message(FATAL_ERROR "ember_add_font(${target}): NAME and FONT are required")
    endif()
    _ember_add_font_tool_target()
    get_property(ember_font GLOBAL PROPERTY EMBER_FONT_EXE)

    # Spleen8x16 -> spleen8x16, MyFont -> my_font
    string(REGEX REPLACE "([a-z0-9])([A-Z])" "\\1_\\2" stem "${ARG_NAME}")
    string(TOLOWER "${stem}" stem)

    get_filename_component(font "${ARG_FONT}" ABSOLUTE)
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/font")
    set(source "${out_dir}/${stem}.font.cpp")
    set(header "${out_dir}/${stem}.font.hpp")
    set(shadow "")
    if(ARG_SHADOW)
        set(shadow "--shadow")
    endif()

    add_custom_command(
        OUTPUT "${source}" "${header}"
        COMMAND "${ember_font}" --input "${font}" --name "${ARG_NAME}"
                --output-dir "${out_dir}" --stem "${stem}" ${shadow}
        DEPENDS "${font}" "${ember_font}" ember_font_tool
        COMMENT "Font ${ARG_NAME} from ${ARG_FONT}"
        VERBATIM)

    target_sources(${target} PRIVATE "${source}" "${header}")
    if(ARG_PUBLIC)
        target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>")
    else()
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endfunction()
