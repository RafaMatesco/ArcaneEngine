#include "platform_window.h"
#include "raylib.h"

namespace engine {

PlatformWindow::~PlatformWindow() {
    Shutdown();
}

bool PlatformWindow::Init(const WindowConfig& config) {
    if (initialized_) return true;

    unsigned int flags = 0;
    if (config.msaa4x) flags |= FLAG_MSAA_4X_HINT;
    if (config.resizable) flags |= FLAG_WINDOW_RESIZABLE;
    if (config.startMaximized) flags |= FLAG_WINDOW_MAXIMIZED;
    if (flags != 0) {
        SetConfigFlags(flags);
    }

    InitWindow(config.width, config.height, config.title);
    if (!IsWindowReady()) {
        return false;
    }

    if (config.startMaximized) {
        const int monitor = GetCurrentMonitor();
        const int monW = GetMonitorWidth(monitor);
        const int monH = GetMonitorHeight(monitor);
        if (monW > 0 && monH > 0) {
            SetWindowSize(monW, monH);
        }
        MaximizeWindow();
    }

    SetExitKey(KEY_NULL);
    SetTargetFPS(config.targetFps);

    initialized_ = true;
    SetCursorLocked(config.lockCursorOnStart);
    return true;
}

void PlatformWindow::Shutdown() {
    if (!initialized_) return;
    if (IsWindowReady()) {
        CloseWindow();
    }
    initialized_ = false;
    cursorLocked_ = false;
}

bool PlatformWindow::ShouldClose() const {
    return !initialized_ || WindowShouldClose();
}

float PlatformWindow::GetRawFrameDelta() const {
    return GetFrameTime();
}

double PlatformWindow::GetElapsedTime() const {
    return GetTime();
}

int PlatformWindow::GetFPS() const {
    return ::GetFPS();
}

int PlatformWindow::GetWidth() const {
    return GetScreenWidth();
}

int PlatformWindow::GetHeight() const {
    return GetScreenHeight();
}

bool PlatformWindow::IsFullscreen() const {
    return IsWindowFullscreen();
}

void PlatformWindow::ToggleFullscreen() {
    ::ToggleFullscreen();
}

void PlatformWindow::SetTargetFPS(int fps) {
    ::SetTargetFPS(fps);
}

void PlatformWindow::SetCursorLocked(bool locked) {
    if (locked == cursorLocked_) return;
    if (locked) {
        DisableCursor();
    } else {
        EnableCursor();
    }
    cursorLocked_ = locked;
}

const char* PlatformWindow::GetClipboardString() const {
    return GetClipboardText();
}

void PlatformWindow::SetClipboardString(const char* text) {
    SetClipboardText(text);
}

void PlatformWindow::BeginFrame() {
    BeginDrawing();
}

void PlatformWindow::EndFrame() {
    EndDrawing();
}

} // namespace engine
