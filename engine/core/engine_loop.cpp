#include "engine_loop.h"
#include <algorithm>

namespace engine {

namespace {
// Executa o callback ao sair do escopo (retorno normal ou exceção): um único caminho de teardown.
template <typename F>
struct ScopeExit {
    F fn;
    ~ScopeExit() { fn(); }
};
template <typename F> ScopeExit(F) -> ScopeExit<F>;
} // namespace

int EngineLoop::Run(IGameApp& app, const LoopConfig& config) {
    if (!window_.Init(config.window)) {
        return 1;
    }

    assets_.Init();
    audio_.Init(assets_);
    renderer_.Init(assets_);
    physics_.Init();

    EngineContext ctx{ window_, input_, commands_, events_, assets_, renderer_, audio_, physics_, false, TimeControl{}, profiler_ };

    // Teardown único e estritamente na ordem inversa da inicialização.
    // app.OnShutdown também roda se OnInit falhar, para o app liberar o que alocou parcialmente.
    ScopeExit teardown{ [&] {
        commands_.Clear();
        events_.Clear();
        app.OnShutdown(ctx);
        physics_.Shutdown();
        renderer_.Shutdown();
        audio_.ReleaseResources();
        assets_.UnloadAll();
        audio_.CloseDevice();
        window_.Shutdown();
    } };

    // Fase 1: Inicialização em Duas Fases (OnInit -> OnStart)
    if (!app.OnInit(ctx)) {
        return 1;
    }
    app.OnStart(ctx);
    commands_.Flush();

    float accumulator = 0.0f;
    float lastAlpha = 0.0f;
    const float fixedDt = (config.fixedDeltaTime > 0.0001f) ? config.fixedDeltaTime : (1.0f / 60.0f);

    while (!window_.ShouldClose() && !ctx.quitRequested) {
        profiler_.BeginFrame();

        const float rawDt = window_.GetRawFrameDelta();
        const float dt = std::clamp(rawDt, 0.0f, config.maxFrameDelta);
        TimeControl& tc = ctx.time;
        tc.timeScale = std::clamp(tc.timeScale, 0.0f, 8.0f);

        // Fase 2: Coleta de Entrada (sempre roda, mesmo pausado: o editor/menus dependem dela)
        {
            ScopedPhase p(profiler_, Phase::Input);
            input_.PollHardware();
            app.ProcessInput(ctx, dt);
        }

        const bool step = tc.paused && tc.stepRequested;
        tc.stepRequested = false;
        const bool simulate = !tc.paused || step;

        if (simulate) {
            float simDt = dt * tc.timeScale;
            if (step) {
                simDt = fixedDt; // exatamente 1 passo fixo
                accumulator = 0.0f;
            }
            accumulator += simDt;

            // Fase 3: Simulação Física em Passo Fixo (FixedUpdate)
            {
                ScopedPhase p(profiler_, Phase::FixedUpdate);
                int steps = 0;
                while (accumulator >= fixedDt && steps < config.maxSubSteps) {
                    app.FixedUpdate(ctx, fixedDt);
                    input_.ClearFixedStepLatches();
                    accumulator -= fixedDt;
                    ++steps;
                    profiler_.AddFixedStep();
                }
                if (steps == config.maxSubSteps && accumulator >= fixedDt) {
                    accumulator = 0.0f;
                }
            }

            lastAlpha = step ? 1.0f : std::clamp(accumulator / fixedDt, 0.0f, 1.0f);

            // Fase 4: Atualização de Quadro (Update)
            {
                ScopedPhase p(profiler_, Phase::Update);
                app.Update(ctx, simDt);
            }

            // Fase 5: Atualização Tardia (LateUpdate)
            {
                ScopedPhase p(profiler_, Phase::LateUpdate);
                app.LateUpdate(ctx, simDt, lastAlpha);
            }
        }
        // Pausado: mantém o último alpha para que o Render reapresente o mesmo estado sem tremor.

        audio_.UpdateStreams();

        // Fase 6: Descarga Segura da Fila Adiada (FlushDeferredQueue)
        {
            ScopedPhase p(profiler_, Phase::Commands);
            commands_.Flush();
        }

        // Fase 7: Renderização com Interpolação Física (Render Passes + Overlay)
        {
            ScopedPhase p(profiler_, Phase::Render);
            window_.BeginFrame();
            app.Render(ctx, lastAlpha);
            app.RenderOverlay(ctx);
        }
        {
            ScopedPhase p(profiler_, Phase::Present);
            window_.EndFrame();
        }

        profiler_.EndFrame();
    }

    return 0;
}

} // namespace engine
