#include "editor_app.h"

#include "engine/core/engine_loop.h"
#include "engine/platform/crash_log.h"

#include <filesystem>

int main(int argc, char** argv) {
    engine::CrashLog::Init("arcane_editor.log", "ARCANE EDITOR CRASH REPORT");

    std::filesystem::path projectDir = (argc > 1 && argv[1][0] != '\0')
        ? std::filesystem::path(argv[1])
        : std::filesystem::current_path();

    editor::EditorApp app(std::move(projectDir));

    engine::LoopConfig cfg;
    cfg.window.title = "Arcane Editor";
    cfg.window.width = 1440;
    cfg.window.height = 900;
    cfg.window.targetFps = 60;          // orçamento fixo de 60 FPS no editor
    cfg.window.resizable = true;
    cfg.window.startMaximized = true;
    cfg.window.msaa4x = true;
    cfg.window.lockCursorOnStart = false;

    engine::EngineLoop loop;
    const int exitCode = loop.Run(app, cfg);

    engine::CrashLog::Shutdown();
    return exitCode;
}
