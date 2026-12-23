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

add_library(arcane_engine STATIC
    engine/platform/platform_window.cpp
    engine/platform/crash_log.cpp
    engine/input/input_manager.cpp
    engine/servers/asset_manager.cpp
    engine/servers/audio_server.cpp
    engine/servers/rendering_server.cpp
    engine/core/engine_loop.cpp
)

# Raiz do repo é PUBLIC: consumidores incluem "engine/core/game_app.h".
# A engine não conhece nenhum código de jogo.
target_include_directories(arcane_engine
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/engine
)

target_link_libraries(arcane_engine PUBLIC raylib)
