#include "engine_loop.h"
#include <algorithm>

namespace engine {

int EngineLoop::Run(IGameApp& app, const LoopConfig& config) {
    if (!window_.Init(config.window)) {
        return 1;
    }

    assets_.Init();
    audio_.Init(assets_);
    renderer_.Init(assets_);

    EngineContext ctx{ window_, input_, commands_, events_, assets_, renderer_, audio_, false };

    // Fase 1: Inicialização em Duas Fases (OnInit -> OnStart)
    if (!app.OnInit(ctx)) {
        app.OnShutdown(ctx);
        events_.Clear();
        renderer_.Shutdown();
        audio_.ReleaseResources();
        assets_.UnloadAll();
        audio_.CloseDevice();
        window_.Shutdown();
        return 1;
    }
    app.OnStart(ctx);
    commands_.Flush();

    float accumulator = 0.0f;
    const float fixedDt = (config.fixedDeltaTime > 0.0001f) ? config.fixedDeltaTime : (1.0f / 60.0f);

    while (!window_.ShouldClose() && !ctx.quitRequested) {
        const float rawDt = window_.GetRawFrameDelta();
        const float dt = std::clamp(rawDt, 0.0f, config.maxFrameDelta);
        accumulator += dt;

        // Fase 2: Coleta de Entrada
        input_.PollHardware();
        app.ProcessInput(ctx, dt);

        // Fase 3: Simulação Física em Passo Fixo (FixedUpdate)
        int steps = 0;
        while (accumulator >= fixedDt && steps < config.maxSubSteps) {
            app.FixedUpdate(ctx, fixedDt);
            input_.ClearFixedStepLatches();
            accumulator -= fixedDt;
            ++steps;
        }
        if (steps == config.maxSubSteps && accumulator >= fixedDt) {
            accumulator = 0.0f;
        }

        const float alpha = std::clamp(accumulator / fixedDt, 0.0f, 1.0f);

        // Fase 4: Atualização de Quadro (Update)
        app.Update(ctx, dt);

        // Fase 5: Atualização Tardia (LateUpdate + streaming de áudio)
        app.LateUpdate(ctx, dt, alpha);
        audio_.UpdateStreams();

        // Fase 6: Descarga Segura da Fila Adiada (FlushDeferredQueue)
        commands_.Flush();

        // Fase 7: Renderização com Interpolação Física (Render Passes + UI Pass)
        window_.BeginFrame();
        app.Render(ctx, alpha);
        window_.EndFrame();
    }

    // Desligamento estritamente na ordem inversa de inicialização
    commands_.Clear();
    events_.Clear();
    app.OnShutdown(ctx);
    renderer_.Shutdown();
    audio_.ReleaseResources();
    assets_.UnloadAll();
    audio_.CloseDevice();
    window_.Shutdown();
    return 0;
}

} // namespace engine
