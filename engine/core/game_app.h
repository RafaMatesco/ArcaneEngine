#pragma once

#include "command_queue.h"
#include "event_bus.h"
#include "../input/input_manager.h"
#include "../platform/platform_window.h"
#include "../servers/asset_manager.h"
#include "../servers/audio_server.h"
#include "../servers/rendering_server.h"

namespace engine {

struct EngineContext {
    PlatformWindow& window;
    InputManager& input;
    DeferredCommandQueue& commands;
    EventBus& events;
    AssetManager& assets;
    RenderingServer& renderer;
    AudioServer& audio;
    bool quitRequested = false;

    void RequestQuit() { quitRequested = true; }
};

// Contrato de Ciclo de Vida Determinístico para qualquer jogo hospedado na Engine (Padrão Unity / Godot / Unreal)
class IGameApp {
public:
    virtual ~IGameApp() = default;

    // 1a. Inicialização interna, alocação de recursos locais e registro de Input Bindings
    virtual bool OnInit(EngineContext& ctx) = 0;

    // 1b. Conexão entre subsistemas já inicializados e assinatura de eventos (EventBus)
    virtual void OnStart(EngineContext& ctx) = 0;

    // 2. Coleta/tradução de intenções de entrada por frame (ex: rotação de câmera 144Hz+, atalhos globais)
    virtual void ProcessInput(EngineContext& ctx, float dt) = 0;

    // 3. Simulação física, colisões e IA determinística em passo fixo constante (ex: 1/60s)
    virtual void FixedUpdate(EngineContext& ctx, float fixedDt) = 0;

    // 4. Lógica de gameplay por frame, UI/menus, timers visuais e sincronização de rede
    virtual void Update(EngineContext& ctx, float dt) = 0;

    // 5. Atualização tardia pós-simulação (câmera interpolada, shake, áudio posicional/ambiente)
    virtual void LateUpdate(EngineContext& ctx, float dt, float alpha) = 0;

    // 7. Renderização do frame (executada após FlushDeferredQueue) usando fator de interpolação alpha [0..1]
    virtual void Render(EngineContext& ctx, float alpha) = 0;

    // Desligamento limpo na ordem inversa de inicialização
    virtual void OnShutdown(EngineContext& ctx) = 0;
};

} // namespace engine
