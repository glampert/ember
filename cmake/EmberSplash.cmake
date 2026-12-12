# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberSplash.cmake
# Brief: ember_add_splash_image(): bakes a PNG into a boot splash source file at build time
#        (tools/crates/ember-splash, engine/renderer/splash.hpp, D-56).
#
#   ember_add_splash_image(my-game NAME MyGame IMAGE art/splash.png [BACKGROUND 16,0,32] [PUBLIC])
#
# Adds <bin>/splash/my_game.splash.cpp to the target and <bin> to its include path, so the game
# includes "splash/my_game.splash.hpp" and points game::Config::splash at ember::splash::kMyGame.
# Generated on every platform (shared game code that names it links on PC, which does not draw
# it yet). Rebaked only when the PNG or the tool changes. PUBLIC passes the include directory on
# to the target's users (the engine's own splash, which the unit tests check).
#
# ember-splash is built once per build tree with cargo from the tools workspace (a no-op build is
# fast and leaves the binary untouched, as for oxide-vusl in EmberVu.cmake).
# ================================================================================================

include_guard(GLOBAL)

function(_ember_add_splash_tool_target)
    if(TARGET ember_splash_tool)
        return()
    endif()
    find_program(EMBER_CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(target_dir "${CMAKE_BINARY_DIR}/tools/ember")
    set(exe "${target_dir}/release/ember-splash${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    add_custom_target(ember_splash_tool
        COMMAND "${EMBER_CARGO}" build --release --locked --quiet -p ember-splash
                --manifest-path "${EMBER_ROOT}/tools/Cargo.toml"
                --target-dir "${target_dir}"
        BYPRODUCTS "${exe}"
        COMMENT "Building ember-splash (cargo)"
        VERBATIM USES_TERMINAL)
    set_property(GLOBAL PROPERTY EMBER_SPLASH_EXE "${exe}")
endfunction()

function(ember_add_splash_image target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "PUBLIC" "NAME;IMAGE;BACKGROUND" "")
    if(NOT ARG_NAME OR NOT ARG_IMAGE)
        message(FATAL_ERROR "ember_add_splash_image(${target}): NAME and IMAGE are required")
    endif()
    if(NOT ARG_BACKGROUND)
        set(ARG_BACKGROUND "0,0,0")
    endif()
    _ember_add_splash_tool_target()
    get_property(ember_splash GLOBAL PROPERTY EMBER_SPLASH_EXE)

    # MyGame -> my_game
    string(REGEX REPLACE "([a-z0-9])([A-Z])" "\\1_\\2" stem "${ARG_NAME}")
    string(TOLOWER "${stem}" stem)

    get_filename_component(image "${ARG_IMAGE}" ABSOLUTE)
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/splash")
    set(source "${out_dir}/${stem}.splash.cpp")
    set(header "${out_dir}/${stem}.splash.hpp")

    add_custom_command(
        OUTPUT "${source}" "${header}"
        COMMAND "${ember_splash}" --input "${image}" --name "${ARG_NAME}"
                --output-dir "${out_dir}" --stem "${stem}" --background "${ARG_BACKGROUND}"
        DEPENDS "${image}" "${ember_splash}" ember_splash_tool
        COMMENT "Splash ${ARG_NAME} from ${ARG_IMAGE}"
        VERBATIM)

    target_sources(${target} PRIVATE "${source}" "${header}")
    if(ARG_PUBLIC)
        target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>")
    else()
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endfunction()
