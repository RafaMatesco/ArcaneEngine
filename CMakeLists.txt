cmake_minimum_required(VERSION 3.20)
project(ArcaneEngine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# raylib (backend RHI). Se o projeto consumidor já declarou o target, reutiliza-o.
if (NOT TARGET raylib)
    include(FetchContent)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        raylib
        GIT_REPOSITORY https://github.com/raysan5/raylib.git
        GIT_TAG 5.5
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(raylib)
endif()

# nlohmann/json: usado apenas nos .cpp de serialização/assets (PRIVATE), sem vazar para os headers públicos.
if (NOT TARGET nlohmann_json::nlohmann_json)
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

add_library(arcane_engine STATIC
    engine/platform/platform_window.cpp
    engine/platform/crash_log.cpp
    engine/input/input_manager.cpp
    engine/servers/asset_manager.cpp
    engine/servers/audio_server.cpp
    engine/servers/rendering_server.cpp
    engine/servers/debug_draw.cpp
    engine/core/engine_loop.cpp
    engine/platform/file_io.cpp
    engine/platform/file_dialog.cpp
    engine/assets/asset_database.cpp
    engine/assets/asset_watcher.cpp
    engine/scene/scene_serializer.cpp
)

# Raiz do repo é PUBLIC: consumidores incluem "engine/core/game_app.h".
# A engine não conhece nenhum código de jogo.
target_include_directories(arcane_engine
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/engine
)

target_link_libraries(arcane_engine PUBLIC raylib PRIVATE nlohmann_json::nlohmann_json)
if (WIN32)
    target_link_libraries(arcane_engine PRIVATE comdlg32)
endif()

# Testes headless (sem janela/GPU). Ligados por padrão apenas quando a engine é o projeto raiz.
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    option(ARCANE_BUILD_TESTS "Compila os testes da engine" ON)
else()
    option(ARCANE_BUILD_TESTS "Compila os testes da engine" OFF)
endif()
# Editor (ImGui). Alvo separado: depende da engine, nunca o contrário.
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    option(ARCANE_BUILD_EDITOR "Compila o arcane_editor" ON)
else()
    option(ARCANE_BUILD_EDITOR "Compila o arcane_editor" OFF)
endif()
if (ARCANE_BUILD_EDITOR)
    add_subdirectory(editor)
endif()

if (ARCANE_BUILD_TESTS)
    enable_testing()
    add_executable(arcane_tests tests/phase2_tests.cpp)
    target_link_libraries(arcane_tests PRIVATE arcane_engine nlohmann_json::nlohmann_json)
    add_test(NAME arcane_tests COMMAND arcane_tests)
endif()
