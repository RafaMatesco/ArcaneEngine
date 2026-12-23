cmake_minimum_required(VERSION 3.20)

# Dependências exclusivas do editor (a engine e o jogo nunca as enxergam).
include(FetchContent)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG docking
    GIT_SHALLOW TRUE
)
FetchContent_Declare(
    rlimgui
    GIT_REPOSITORY https://github.com/raylib-extras/rlImGui.git
    GIT_TAG main
    GIT_SHALLOW TRUE
)
FetchContent_GetProperties(imgui)
if (NOT imgui_POPULATED)
    FetchContent_Populate(imgui)
endif()
FetchContent_GetProperties(rlimgui)
if (NOT rlimgui_POPULATED)
    FetchContent_Populate(rlimgui)
endif()

add_library(arcane_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${rlimgui_SOURCE_DIR}/rlImGui.cpp
)
target_include_directories(arcane_imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/misc/cpp
    ${rlimgui_SOURCE_DIR}
)
# Sem Font Awesome embutido: menos memória e tempo de startup.
target_compile_definitions(arcane_imgui PUBLIC NO_FONT_AWESOME)
target_link_libraries(arcane_imgui PUBLIC raylib)

add_executable(arcane_editor
    main.cpp
    editor_app.cpp
    editor_panels.cpp
    gizmo.cpp
)
target_link_libraries(arcane_editor PRIVATE arcane_engine arcane_imgui nlohmann_json::nlohmann_json)
