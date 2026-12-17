# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: bump-cube: a cube lit per texel through palettes lit every frame (R5, the M3 gate scene,
#        D-65), with its smoketest references per platform.
# ================================================================================================

ember_add_game_executable(bump-cube SOURCES main.cpp IRX_MODULES ps2kbd)

set(assets "${CMAKE_CURRENT_SOURCE_DIR}/assets")
foreach(entry "Bricks|Bricks113A" "PavingStones|PavingStones138" "DiamondPlate|DiamondPlate008C")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 name)
    list(GET parts 1 id)
    ember_add_material(bump-cube NAME ${name}
        COLOR "${assets}/${id}/${id}_1K-JPG_Color.jpg"
        NORMAL "${assets}/${id}/${id}_1K-JPG_NormalGL.jpg")
endforeach()

ember_add_game_references(bump-cube DIR "${CMAKE_CURRENT_SOURCE_DIR}/references")
