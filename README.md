# Arcane Engine

Engine 3D leve em **C++20** sobre **raylib 5.5**, usada pelo jogo [ArcaneHeist](https://github.com/RafaMatesco/GameDev). Biblioteca estática CMake `arcane_engine`, 100% agnóstica a regras de jogo.

## Estrutura
```
engine/
├── platform/   input_codes.h, platform_window.h/.cpp (janela, tempo, cursor, fullscreen, clipboard), crash_log.h/.cpp (SEH/sinais + log)
├── core/       command_queue.h (DeferredCommandQueue), event_bus.h (Pub/Sub tipado, zero RTTI),
│               object_pool.h (FlatPool<T>, swap-and-pop O(1)), game_app.h (EngineContext + IGameApp), engine_loop.h/.cpp
├── input/      input_manager.h/.cpp (ActionId/AxisId + latch para FixedUpdate)
└── servers/    asset_manager (cache refcounted com Handles geracionais), audio_server (SFX, BGM, síntese procedural),
                physics_queries.h (AABB, cilindro-esfera), rendering_server (ViewFrustum 6 planos, toon shader, 4 render passes)
```

## Contrato de ciclo de vida (`engine::IGameApp`)
`OnInit` → `OnStart` → por frame: `ProcessInput` → `FixedUpdate` (60 Hz, acumulador, máx. 5 sub-steps) → `Update` → `LateUpdate(alpha)` → flush de `DeferredCommandQueue` → `Render(alpha)` → `OnShutdown` (teardown reverso).

O jogo implementa `IGameApp` e chama `engine::EngineLoop::Run(app, config)`.

## Uso via CMake
```cmake
include(FetchContent)
FetchContent_Declare(arcane_engine
    GIT_REPOSITORY https://github.com/RafaMatesco/ArcaneEngine.git
    GIT_TAG main)
FetchContent_MakeAvailable(arcane_engine)
target_link_libraries(MeuJogo PRIVATE arcane_engine)   # raylib vem transitivamente
```
Includes: `#include "engine/core/game_app.h"`.

Para desenvolvimento local lado a lado: `-DFETCHCONTENT_SOURCE_DIR_ARCANE_ENGINE=R:/Dev/ArcaneEngine`.


## Compilação e Execução

### Pré-requisitos
- **CMake** 3.20 ou superior
- Compilador **C++20** (MSVC / Visual Studio 2022+, Clang ou GCC)
- **Git** e acesso à internet na primeira configuração (o CMake baixa automaticamente `raylib 5.5`, `nlohmann/json`, `Dear ImGui` e `rlImGui` via `FetchContent`)

### Compilar tudo (Engine + Editor + Testes)
Na raiz do repositório:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

### Para rodar o editor, basta executar o seguinte comando no terminal:
- Troque o caminho da raíz do projeto para o seu caminho
```bash
.\build\editor\Release\arcane_editor.exe "R:\Dev\ArcaneEngine\"
```

## Invariantes
1. Nada em `engine/` pode incluir código de jogo.
2. Sem I/O de disco ou alocações recorrentes no hot path; carregue assets via `AssetManager` na inicialização.
3. Mutações estruturais via `DeferredCommandQueue`; comunicação entre sistemas via `EventBus`.
4. `Render` é somente-leitura sobre o estado da simulação.
