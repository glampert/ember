# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberCook.cmake
# Brief: ember_add_package(): a package manifest cooked into an .epk by ember-cook at build time
#        (tools/crates/ember-cook, D-68).
#
#   ember_add_package(my-game MANIFEST assets/main.package.json [NAME main])
#
# Writes <build>/bin/packages/my-game/main.epk (NAME defaults to the manifest's stem without
# ".package"), which the game mounts as "data/packages/my-game/main.epk"; ember-run brings the
# folder into a PCSX2 run's. ember-cook writes a depfile naming the manifest and every asset, so
# the package is cooked again only when one of them (or the tool) changes. Cooked assets are
# cached in <build>/cache/cook/. ember-cook is built once per build tree with cargo from the tools
# workspace.
# ================================================================================================

include_guard(GLOBAL)

# The ember_cook_tool target and EMBER_COOK_EXE, made once per build tree.
function(_ember_add_cook_tool_target)
    if(TARGET ember_cook_tool)
        return()
    endif()
    find_program(EMBER_CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(target_dir "${CMAKE_BINARY_DIR}/tools/ember")
    set(exe "${target_dir}/release/ember-cook${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    add_custom_target(ember_cook_tool
        COMMAND "${EMBER_CARGO}" build --release --locked --quiet -p ember-cook
                --manifest-path "${EMBER_ROOT}/tools/Cargo.toml"
                --target-dir "${target_dir}"
        BYPRODUCTS "${exe}"
        COMMENT "Building ember-cook (cargo)"
        VERBATIM USES_TERMINAL)
    set_property(GLOBAL PROPERTY EMBER_COOK_EXE "${exe}")
endfunction()

function(ember_add_package target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "MANIFEST;NAME" "")
    if(NOT ARG_MANIFEST)
        message(FATAL_ERROR "ember_add_package(${target}): MANIFEST is required")
    endif()
    get_filename_component(manifest "${ARG_MANIFEST}" ABSOLUTE)
    if(NOT ARG_NAME)
        get_filename_component(ARG_NAME "${manifest}" NAME_WE) # main.package.json -> main
    endif()
    _ember_add_cook_tool_target()
    get_property(ember_cook GLOBAL PROPERTY EMBER_COOK_EXE)

    set(package "${CMAKE_BINARY_DIR}/bin/packages/${target}/${ARG_NAME}.epk")
    set(depfile "${CMAKE_CURRENT_BINARY_DIR}/${target}-${ARG_NAME}.epk.d")

    add_custom_command(
        OUTPUT "${package}"
        COMMAND "${ember_cook}" cook "${manifest}" --out "${package}"
                --cache "${CMAKE_BINARY_DIR}/cache/cook" --depfile "${depfile}"
        DEPENDS "${manifest}" "${ember_cook}" ember_cook_tool
        DEPFILE "${depfile}"
        COMMENT "Cooking ${target}'s package ${ARG_NAME}"
        VERBATIM)

    add_custom_target(${target}_package_${ARG_NAME} DEPENDS "${package}")
    add_dependencies(${target} ${target}_package_${ARG_NAME})
endfunction()
