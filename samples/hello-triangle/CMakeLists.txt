# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: hello-triangle, the M0 bring-up sample.
#
#   PS2: clears the screen, draws a triangle through a VUSL program on VU1, starts an embedded IRX.
#   PC:  opens a window (GPU output arrives with the Vulkan backend in milestone M3).
# ================================================================================================

ember_add_game_executable(hello-triangle
    SOURCES      main.cpp
    PS2_SOURCES  ps2/hello_ps2.cpp
    PC_SOURCES   pc/hello_pc.cpp
    VU_PROGRAMS  ps2/hello_triangle.vusl
    IRX_MODULES  libsd
    PS2_LIBS     draw graph packet2 dma patches
    PC_LIBS      glfw)
