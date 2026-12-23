#pragma once

#include <cstdint>

namespace engine {

struct WindowConfig {
    const char* title = "Engine App";
    int width = 1280;
    int height = 720;
    int targetFps = 0;
    bool resizable = true;
    bool startMaximized = true;
    bool msaa4x = true;
    bool lockCursorOnStart = true;
};

class PlatformWindow {
public:
    PlatformWindow() = default;
    ~PlatformWindow();

    PlatformWindow(const PlatformWindow&) = delete;
    PlatformWindow& operator=(const PlatformWindow&) = delete;

    bool Init(const WindowConfig& config);
    void Shutdown();

    bool ShouldClose() const;
    float GetRawFrameDelta() const;
    double GetElapsedTime() const;
    int GetFPS() const;

    int GetWidth() const;
    int GetHeight() const;

    bool IsFullscreen() const;
    void ToggleFullscreen();
    void SetTargetFPS(int fps);

    void SetCursorLocked(bool locked);
    bool IsCursorLocked() const { return cursorLocked_; }

    const char* GetClipboardString() const;
    void SetClipboardString(const char* text);

    void BeginFrame();
    void EndFrame();

private:
    bool initialized_ = false;
    bool cursorLocked_ = false;
};

} // namespace engine
