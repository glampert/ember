# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberTex.cmake
# Brief: ember-tex, Ember's image baker (tools/crates/ember-tex, D-64), built once per build tree
#        with cargo from the tools workspace, for EmberSplash.cmake (the boot splash, baked into
#        C++). Textures, materials and displacement maps are cooked into packages by ember-cook
#        (ember_add_package, EmberCook.cmake; D-71), which links ember-tex's library.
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
