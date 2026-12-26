# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: displace-cube: a cube whose faces' height maps VU1 moves out along their normals, with the
#        relief the points leave out lit through palettes (R6, D-66), and its smoketest references
#        per platform. The colour and normal maps are bump-cube's sources, baked here again.
# ================================================================================================

ember_add_game_executable(displace-cube SOURCES main.cpp IRX_MODULES ps2kbd)

set(bump_assets "${CMAKE_CURRENT_SOURCE_DIR}/../bump-cube/assets")
set(assets "${CMAKE_CURRENT_SOURCE_DIR}/assets")
foreach(entry "Bricks|Bricks113A" "PavingStones|PavingStones138")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 name)
    list(GET parts 1 id)
    ember_add_material(displace-cube NAME ${name}
        COLOR "${bump_assets}/${id}/${id}_1K-JPG_Color.jpg"
        NORMAL "${bump_assets}/${id}/${id}_1K-JPG_NormalGL.jpg")
    ember_add_displacement(displace-cube NAME ${name}
        HEIGHT "${assets}/${id}/${id}_1K-JPG_Displacement.jpg")
endforeach()

ember_add_game_references(displace-cube DIR "${CMAKE_CURRENT_SOURCE_DIR}/references")
