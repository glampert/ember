# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberSplash.cmake
# Brief: ember_add_splash_image(): bakes an image (PNG, JPEG or TGA) into a boot splash source file
#        at build time (`ember-tex splash`, tools/crates/ember-tex, engine/renderer/splash.hpp, D-56).
#
#   ember_add_splash_image(my-game NAME MyGame IMAGE art/splash.png [BACKGROUND 16,0,32] [PUBLIC])
#
# Adds <bin>/splash/my_game.splash.cpp to the target and <bin> to its include path, so the game
# includes "splash/my_game.splash.hpp" and points game::Config::splash at ember::splash::kMyGame.
# Generated on every platform (shared game code that names it links on PC, which does not draw
# it yet). Rebaked only when the PNG or the tool changes. PUBLIC passes the include directory on
# to the target's users (the engine's own splash, which the unit tests check).
#
# ember-tex is built once per build tree with cargo from the tools workspace (EmberTex.cmake; a
# no-op build is fast and leaves the binary untouched, as for oxide-vusl in EmberVu.cmake).
# ================================================================================================

include_guard(GLOBAL)

include(EmberTex) # ember-tex, which bakes splashes too (ember-tex splash)

function(ember_add_splash_image target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "PUBLIC" "NAME;IMAGE;BACKGROUND" "")
    if(NOT ARG_NAME OR NOT ARG_IMAGE)
        message(FATAL_ERROR "ember_add_splash_image(${target}): NAME and IMAGE are required")
    endif()
    if(NOT ARG_BACKGROUND)
        set(ARG_BACKGROUND "0,0,0")
    endif()
    _ember_add_tex_tool_target()
    get_property(ember_tex GLOBAL PROPERTY EMBER_TEX_EXE)

    # MyGame -> my_game
    string(REGEX REPLACE "([a-z0-9])([A-Z])" "\\1_\\2" stem "${ARG_NAME}")
    string(TOLOWER "${stem}" stem)

    get_filename_component(image "${ARG_IMAGE}" ABSOLUTE)
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/splash")
    set(source "${out_dir}/${stem}.splash.cpp")
    set(header "${out_dir}/${stem}.splash.hpp")

    add_custom_command(
        OUTPUT "${source}" "${header}"
        COMMAND "${ember_tex}" splash --input "${image}" --name "${ARG_NAME}"
                --output-dir "${out_dir}" --stem "${stem}" --background "${ARG_BACKGROUND}"
        DEPENDS "${image}" "${ember_tex}" ember_tex_tool
        COMMENT "Splash ${ARG_NAME} from ${ARG_IMAGE}"
        VERBATIM)

    target_sources(${target} PRIVATE "${source}" "${header}")
    if(ARG_PUBLIC)
        target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>")
    else()
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endfunction()
