#pragma once

#include "command_queue.h"
#include "event_bus.h"
#include "profiler.h"
#include "../input/input_manager.h"
#include "../platform/platform_window.h"
#include "../servers/asset_manager.h"
#include "../servers/audio_server.h"
#include "../servers/physics_server.h"
#include "../servers/rendering_server.h"

namespace engine {

// Controle de tempo de simulação. Afeta FixedUpdate/Update/LateUpdate; Input, Render e áudio seguem rodando.
// Base para pausa de jogo, câmera lenta e execução passo-a-passo (debug e editor).
struct TimeControl {
    bool paused = false;
    float timeScale = 1.0f;     // multiplica o dt de simulação; clamp [0, 8] aplicado pelo loop
    bool stepRequested = false; // com paused=true: executa exatamente 1 FixedUpdate + 1 Update e se consome

    void RequestStep() { stepRequested = true; }
};

struct EngineContext {
    PlatformWindow& window;
    InputManager& input;
    DeferredCommandQueue& commands;
    EventBus& events;
    AssetManager& assets;
    RenderingServer& renderer;
    AudioServer& audio;
    PhysicsServer& physics;
    bool quitRequested = false;
    TimeControl time{};
    Profiler& profiler;

    void RequestQuit() { quitRequested = true; }
};

// Contrato de Ciclo de Vida Determinístico para qualquer app hospedado na Engine (jogo ou editor).
// Apenas OnInit e Render são obrigatórios; os demais têm implementação vazia por padrão.
class IGameApp {
public:
    virtual ~IGameApp() = default;

    // 1a. Inicialização interna, alocação de recursos locais e registro de Input Bindings
    virtual bool OnInit(EngineContext& ctx) = 0;

    // 1b. Conexão entre subsistemas já inicializados e assinatura de eventos (EventBus)
    virtual void OnStart(EngineContext&) {}

    // 2. Coleta/tradução de intenções de entrada por frame
    virtual void ProcessInput(EngineContext&, float /*dt*/) {}

    // 3. Simulação física, colisões e IA determinística em passo fixo constante
    virtual void FixedUpdate(EngineContext&, float /*fixedDt*/) {}

    // 4. Lógica por frame, UI/menus, timers visuais
    virtual void Update(EngineContext&, float /*dt*/) {}

    // 5. Atualização tardia pós-simulação (câmera interpolada, shake, áudio posicional)
    virtual void LateUpdate(EngineContext&, float /*dt*/, float /*alpha*/) {}

    // 7. Renderização do frame (após o flush da fila adiada), alpha de interpolação em [0..1]
    virtual void Render(EngineContext& ctx, float alpha) = 0;

    // 8. Overlay 2D sobre o frame (ferramentas, HUD de debug, UI de editor), dentro do mesmo Begin/EndDrawing.
    virtual void RenderOverlay(EngineContext&) {}

    // Desligamento limpo na ordem inversa de inicialização
    virtual void OnShutdown(EngineContext&) {}
};

} // namespace engine
