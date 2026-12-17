# ================================================================================================
# Ember Engine: A PlayStation 2 Game Engine
# License: MIT OR Apache-2.0
# File: CMakeLists.txt
# Brief: material-test: bump-cube's three materials as ember-tex bakes them (R4, D-64), each colour
#        map and normal map drawn at 1:1 and checked against the baked data.
# ================================================================================================

ember_add_game_executable(material-test SOURCES main.cpp)

set(assets "${EMBER_ROOT}/samples/bump-cube/assets")
foreach(entry "Bricks|Bricks113A" "PavingStones|PavingStones138" "DiamondPlate|DiamondPlate008C")
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 name)
    list(GET parts 1 id)
    ember_add_material(material-test NAME ${name}
        COLOR "${assets}/${id}/${id}_1K-JPG_Color.jpg"
        NORMAL "${assets}/${id}/${id}_1K-JPG_NormalGL.jpg")
endforeach()
