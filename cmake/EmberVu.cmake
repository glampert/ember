# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberVu.cmake
# Brief: ember_add_vu_programs(): compiles VUSL programs for VU1 and links them into a target.
#
#   ember_add_vu_programs(<target> [PUBLIC] SOURCES a.vusl b.vusl [DEPENDS shared.vush ...])
#
# PUBLIC lets the target's dependents include the generated headers too (the engine's tests read
# its programs' layouts).
#
# Per program:  oxide-vusl --warnings-as-errors --header=<bin>/vu/a.vusl.hpp -o<bin>/vu/a.vsm a.vusl
#               dvp-as <bin>/vu/a.vsm -o <bin>/vu/a.vu.o
# The generated header is the EE<->VU contract: include it as "vu/a.vusl.hpp" and static_assert the
# EE-side structs against it. oxide-vusl comes from the external/oxide-vcl submodule and is built
# once per build tree with cargo (a no-op build is fast and leaves the binary untouched, so the
# programs only recompile when their sources or the compiler change).
# ================================================================================================

include_guard(GLOBAL)

function(_ember_add_oxide_vusl_target)
    if(TARGET ember_oxide_vusl)
        return()
    endif()
    find_program(EMBER_CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(target_dir "${CMAKE_BINARY_DIR}/tools/oxide-vcl")
    set(exe "${target_dir}/release/oxide-vusl${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    add_custom_target(ember_oxide_vusl
        COMMAND "${EMBER_CARGO}" build --release --locked --quiet --bin oxide-vusl
                --manifest-path "${EMBER_ROOT}/external/oxide-vcl/Cargo.toml"
                --target-dir "${target_dir}"
        BYPRODUCTS "${exe}"
        COMMENT "Building oxide-vusl (cargo)"
        VERBATIM USES_TERMINAL)
    set_property(GLOBAL PROPERTY EMBER_OXIDE_VUSL_EXE "${exe}")
endfunction()

function(ember_add_vu_programs target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "PUBLIC" "" "SOURCES;DEPENDS")
    if(NOT EMBER_PLATFORM_PS2)
        return()
    endif()
    _ember_add_oxide_vusl_target()
    get_property(oxide_vusl GLOBAL PROPERTY EMBER_OXIDE_VUSL_EXE)

    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/vu")
    set(extra_depends "")
    foreach(dep IN LISTS ARG_DEPENDS)
        get_filename_component(dep_abs "${dep}" ABSOLUTE)
        list(APPEND extra_depends "${dep_abs}")
    endforeach()

    foreach(src IN LISTS ARG_SOURCES)
        get_filename_component(src_abs "${src}" ABSOLUTE)
        get_filename_component(name "${src}" NAME_WE)
        set(vsm "${out_dir}/${name}.vsm")
        set(header "${out_dir}/${name}.vusl.hpp")
        set(object "${out_dir}/${name}.vu.o")

        add_custom_command(
            OUTPUT "${vsm}" "${header}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${out_dir}"
            COMMAND "${oxide_vusl}" --warnings-as-errors "--header=${header}" "-o${vsm}" "${src_abs}"
            DEPENDS "${src_abs}" ${extra_depends} "${oxide_vusl}" ember_oxide_vusl
            COMMENT "VUSL ${name}.vusl"
            VERBATIM)
        add_custom_command(
            OUTPUT "${object}"
            COMMAND "${EMBER_DVP_AS}" "${vsm}" -o "${object}"
            DEPENDS "${vsm}"
            COMMENT "dvp-as ${name}.vsm"
            VERBATIM)

        set_source_files_properties("${object}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
        target_sources(${target} PRIVATE "${object}" "${header}")
    endforeach()

    # Generated headers are included as "vu/<name>.vusl.hpp".
    if(ARG_PUBLIC)
        target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
    else()
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endfunction()
