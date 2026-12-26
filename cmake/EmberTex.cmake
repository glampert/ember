# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberTex.cmake
# Brief: ember-tex, Ember's image baker (tools/crates/ember-tex, D-64), ember_add_material(): a
#        colour map and a NormalGL map baked at build time into a renderer::MaterialImage
#        (engine/renderer/material_image.hpp), and ember_add_displacement(): a height map baked into
#        a renderer::DisplacementImage (engine/renderer/displacement_image.hpp, D-66).
#        EmberSplash.cmake runs the same tool.
#
#   ember_add_material(my-game NAME Bricks COLOR assets/Bricks_Color.jpg
#                      NORMAL assets/Bricks_NormalGL.jpg [SIZE 512] [PUBLIC])
#
# Adds <bin>/material/bricks.material.cpp to the target and <bin> to its include path, so the code
# includes "material/bricks.material.hpp" and uses ember::material::kBricks. Rebaked only when a
# map or the tool changes. SIZE (default 512) is the baked maps' width and height, a power of two
# from 128 to 1024. PUBLIC passes the include directory on to the target's users. ember-tex is
# built once per build tree with cargo from the tools workspace.
#
#   ember_add_displacement(my-game NAME Bricks HEIGHT assets/Bricks_Displacement.jpg [SIZE 512]
#                          [DEPTH 0.06] [EDGE_FADE 0.0625] [PUBLIC])
#
# Adds <bin>/displacement/bricks.displacement.cpp the same way ("displacement/
# bricks.displacement.hpp", ember::displacement::kBricks). SIZE is the relief map's width and
# height, DEPTH the displacement at height 1 over the surface's side that the relief's normals are
# made for, EDGE_FADE the share of the side over which heights fall to 0 at the borders.
# ================================================================================================

include_guard(GLOBAL)

# The ember_tex_tool target and EMBER_TEX_EXE, made once per build tree.
function(_ember_add_tex_tool_target)
    if(TARGET ember_tex_tool)
        return()
    endif()
    find_program(EMBER_CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(target_dir "${CMAKE_BINARY_DIR}/tools/ember")
    set(exe "${target_dir}/release/ember-tex${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    add_custom_target(ember_tex_tool
        COMMAND "${EMBER_CARGO}" build --release --locked --quiet -p ember-tex
                --manifest-path "${EMBER_ROOT}/tools/Cargo.toml"
                --target-dir "${target_dir}"
        BYPRODUCTS "${exe}"
        COMMENT "Building ember-tex (cargo)"
        VERBATIM USES_TERMINAL)
    set_property(GLOBAL PROPERTY EMBER_TEX_EXE "${exe}")
endfunction()

function(ember_add_material target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "PUBLIC" "NAME;COLOR;NORMAL;SIZE" "")
    if(NOT ARG_NAME OR NOT ARG_COLOR OR NOT ARG_NORMAL)
        message(FATAL_ERROR "ember_add_material(${target}): NAME, COLOR and NORMAL are required")
    endif()
    if(NOT ARG_SIZE)
        set(ARG_SIZE 512)
    endif()
    _ember_add_tex_tool_target()
    get_property(ember_tex GLOBAL PROPERTY EMBER_TEX_EXE)

    # Bricks -> bricks, PavingStones -> paving_stones
    string(REGEX REPLACE "([a-z0-9])([A-Z])" "\\1_\\2" stem "${ARG_NAME}")
    string(TOLOWER "${stem}" stem)

    get_filename_component(color "${ARG_COLOR}" ABSOLUTE)
    get_filename_component(normal "${ARG_NORMAL}" ABSOLUTE)
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/material")
    set(source "${out_dir}/${stem}.material.cpp")
    set(header "${out_dir}/${stem}.material.hpp")

    add_custom_command(
        OUTPUT "${source}" "${header}"
        COMMAND "${ember_tex}" material --color "${color}" --normal "${normal}" --name "${ARG_NAME}"
                --output-dir "${out_dir}" --stem "${stem}" --size "${ARG_SIZE}"
        DEPENDS "${color}" "${normal}" "${ember_tex}" ember_tex_tool
        COMMENT "Material ${ARG_NAME} from ${ARG_COLOR} and ${ARG_NORMAL}"
        VERBATIM)

    target_sources(${target} PRIVATE "${source}" "${header}")
    if(ARG_PUBLIC)
        target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>")
    else()
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endfunction()

function(ember_add_displacement target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "PUBLIC" "NAME;HEIGHT;SIZE;DEPTH;EDGE_FADE" "")
    if(NOT ARG_NAME OR NOT ARG_HEIGHT)
        message(FATAL_ERROR "ember_add_displacement(${target}): NAME and HEIGHT are required")
    endif()
    if(NOT ARG_SIZE)
        set(ARG_SIZE 512)
    endif()
    if(NOT ARG_DEPTH)
        set(ARG_DEPTH 0.06)
    endif()
    if(NOT ARG_EDGE_FADE)
        set(ARG_EDGE_FADE 0.0625)
    endif()
    _ember_add_tex_tool_target()
    get_property(ember_tex GLOBAL PROPERTY EMBER_TEX_EXE)

    string(REGEX REPLACE "([a-z0-9])([A-Z])" "\\1_\\2" stem "${ARG_NAME}")
    string(TOLOWER "${stem}" stem)

    get_filename_component(height "${ARG_HEIGHT}" ABSOLUTE)
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/displacement")
    set(source "${out_dir}/${stem}.displacement.cpp")
    set(header "${out_dir}/${stem}.displacement.hpp")

    add_custom_command(
        OUTPUT "${source}" "${header}"
        COMMAND "${ember_tex}" displacement --height "${height}" --name "${ARG_NAME}"
                --output-dir "${out_dir}" --stem "${stem}" --size "${ARG_SIZE}"
                --depth "${ARG_DEPTH}" --edge-fade "${ARG_EDGE_FADE}"
        DEPENDS "${height}" "${ember_tex}" ember_tex_tool
        COMMENT "Displacement ${ARG_NAME} from ${ARG_HEIGHT}"
        VERBATIM)

    target_sources(${target} PRIVATE "${source}" "${header}")
    if(ARG_PUBLIC)
        target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>")
    else()
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endfunction()
