# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: EmberWarnings.cmake
# Brief: ember::warnings, the strict warning set for Ember's own code (engine, samples, tests).
#        Third-party code in external/ and SDK headers never get it: they are separate targets
#        or included as SYSTEM directories. Games opt in by linking ember::warnings.
# ================================================================================================

include_guard(GLOBAL)

add_library(ember_warnings INTERFACE)
add_library(ember::warnings ALIAS ember_warnings)

# The doom3-bfg-ps2 set (docs/architecture/build.md §2.2).
target_compile_options(ember_warnings INTERFACE
    -Wall -Wextra -Werror
    -Wshadow -Wdouble-promotion -Wconversion -Wsign-conversion
    -Wformat=2 -Wno-format-nonliteral -Wundef -Wpointer-arith
    -Wcast-align -Wwrite-strings -Wredundant-decls -Wnull-dereference
    "$<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor;-Woverloaded-virtual>"
    -Wvla)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(ember_warnings INTERFACE
        -Wlogical-op -Wduplicated-cond -Wduplicated-branches)
endif()
