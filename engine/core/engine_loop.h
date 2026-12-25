#pragma once

#include "command_queue.h"
#include "event_bus.h"
#include "game_app.h"
#include "profiler.h"
#include "../input/input_manager.h"
#include "../platform/platform_window.h"
#include "../servers/asset_manager.h"
#include "../servers/audio_server.h"
#include "../servers/physics_server.h"
#include "../servers/rendering_server.h"

namespace engine {

struct LoopConfig {
    WindowConfig window{};
    float fixedDeltaTime = 1.0f / 60.0f; // 60 Hz determinístico para física e colisões
    float maxFrameDelta  = 0.25f;        // Proteção contra "spiral of death" em travamentos/alt-tab
    int maxSubSteps      = 5;            // Limite de sub-passos físicos por frame
};

class EngineLoop {
public:
    int Run(IGameApp& app, const LoopConfig& config = {});

private:
    PlatformWindow window_{};
    InputManager input_{};
    DeferredCommandQueue commands_{};
    EventBus events_{};
    AssetManager assets_{};
    RenderingServer renderer_{};
    AudioServer audio_{};
    PhysicsServer physics_{};
    Profiler profiler_{};
};

} // namespace engine
