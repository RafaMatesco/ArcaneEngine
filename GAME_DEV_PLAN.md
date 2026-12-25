# GAME_DEV_PLAN.md — Arcane Run (Grimoire Run)

> **Status:** Proposta de Arquitetura e Game Design para Aprovação (`/plan`)  
> **Engine Base:** ArcaneEngine (C++20 / raylib 5.5 / Jolt Physics 5.2.0 / ImGui)  
> **Diretriz Inviolável:** Fronteira **Engine vs. Game** 100% íntegra — zero regra de negócio do jogo em `engine/`.

> [!NOTE]
> **Análise Visual das 5 Imagens de Referência Incorporada:** Os 5 screenshots de referência foram analisados em detalhe (proporções de HUD, grade multi-célula `W×H` do inventário, marcadores projetados 3D→2D, câmera sobre o ombro, átrio de 2 andares e verticalidade urbana) e traduzidos integralmente para a estética **Dark Gothic-Urban + Magias Intensamente Luminosas** de **Vespera**.

---

## 1. Diagnóstico Real de Capacidades da ArcaneEngine

Auditoria direta dos arquivos reais em `r:\Dev\ArcaneEngine`:

| Subsistema | O que JÁ existe no repositório | Lacunas / Extensões Genéricas Necessárias na **Engine** (`engine/`) | Módulos da Camada de **Jogo** (`game/`) |
| :--- | :--- | :--- | :--- |
| **Core & Loop** | `EngineLoop` (60 Hz fixo + interpolação `alpha`), `IGameApp`, `EventBus`, `DeferredCommandQueue`, `FlatPool<T>`, `Profiler`, `TimeControl` | Nenhuma lacuna bloqueante no Marco 1. No Marco 3: abstração `NetworkTransport` (cliente-servidor) | `ArcaneRunApp : IGameApp`, `GameState`, `SessionManager`, `EclipseScheduler` |
| **ECS, Reflexão & Serialização** | `Scene` (denso + hierarquia pai/filho + `Destroy` adiado), `TypeRegistry`, `SceneSerializer` (`.scene`/`.prefab` atômico), `SceneSchemaGenerator` | Suporte opcional a `PropType::Asset` para `.json` de dados ou carregamento via `AssetDatabase` | `GameDataLoader` (Grimórios, Feitiços, Runas, Itens, Veículos) |
| **Animação & Personagens Modulares** | `Animator`, `SkinnedMeshRenderer` (`skeletonSource`, `surfaceOffset`, `hiddenMeshMask`, `autoMaskCovered` com `ModelOcclusionMask` GPU), `BoneAttachment`, `RenderingServer::UpdateSkinnedModel` (normais corrigidas) | **Blend/Crossfade entre clips** no `Animator` (hoje troca seca por frame) + **Upper-Body Mask** (para correr enquanto conjura/mira) | `CharacterAnimController` (Idle/Run/Cast/Channel/Surrender/AntiMagicSlash), Grimório flutuante + túnicas/mantos modulares |
| **Renderização & Estética Dark + Emissive** | `RenderingServer` (Frustum Culling, sorting por `ModelHandle`), Toon Shader com **1 Directional + até 8 Point Lights**, `DebugDraw`, `VfxOrb/Particle/Cylinder` básicos | **Crítico (Marco 1):**<br>1. **Ambiente Noturno & Fog configurável** (hoje `fogColor` é azul claro fixo `vec3(0.62, 0.78, 0.92)` no shader!).<br>2. **Pass Emissive + Post-Processing Bloom** (RenderTexture HDR/ping-pong blur para magias neon brilharem no escuro).<br>3. **Culling/Seleção das 8 Point Lights mais próximas** da câmera.<br>4. **ParticleSystem genérico com `FlatPool`** (billboards/ribbons/decais de círculos rúnicos + chuva). | `MagicVfxSystem` (círculos mágicos, páginas brilhantes, feixes, lâminas de Anti-Magia, aura de Mana Skin e domo de Mana Zone), `WeatherAtmosphere` (chuva/neblina de Vespera) |
| **Física 3D & Combate** | `PhysicsServer` (Jolt 5.2.0 via PIMPL), `RigidBody`, `Collider` (Box/Sphere/Capsule/Mesh composto com filhos), `CharacterController` (`CharacterVirtual` com gravidade, `grounded`, degraus, rampas), 32 `CollisionLayers`, `CollisionEnter/Exit` e `TriggerEnter/Exit`, `Raycast` | **Marco 1:**<br>1. **OverlapSphere / OverlapBox / SweepCast** no `PhysicsServer` (essencial para explosões de Fogo, área de Gravidade e arco de corte de Anti-Magia).<br>2. **Física Veicular** encapsulando `JPH::VehicleConstraint` (`WheeledVehicleController`) atrás de um componente genérico `VehicleComponent`.<br>3. **Aplicação de forças/impulsos** (`AddImpulse`, `SetLinearVelocity`, `SetGravityFactor` em runtime) para Gravidade e empurrão de Água/Vento. | `SpellCombatSystem`, `AntiMagicNullifier`, `VehicleController` (turbo rúnico, danos, imobilização por Gravidade/Correntes), `HeistVaultSystem` |
| **Áudio** | `AudioServer` com SFX, BGM, síntese procedural, `AudioSource` espacial + `AudioListener` | Suporte a **pool de vozes SFX espaciais one-shot** (`PlaySound3D` sem alocar `Music` stream por explosão/feitiço) | `GameAudioBank` (conjuração por atributo, zumbido de Mana Skin, corte metálico/abissal de Anti-Magia, sirene rúnica, chuva) |
| **UI In-Game (HUD)** | `HudRenderer` 2D separado do ImGui (`UICanvas`, `UIPanel`, `UIText`, `UIBar`) | **Crítico (Marco 1):**<br>1. **Âncoras responsivas** (`TopLeft`, `TopCenter`, `BottomRight`, etc.).<br>2. **`UIImage`** (ícones de feitiços, minimapa render-to-texture com borda pulsante de alerta, retratos) e **fontes `.ttf`** via `AssetManager::LoadFont`.<br>3. **Projeção `WorldToScreen` 3D→2D** no `HudRenderer` para marcadores flutuantes (`!`, timer `02:46`, nome de NPCs/jogadores e ícone do Runógrafo).<br>4. **`UIButton` / interatividade 2D** (hover, clique, drag-and-drop e `Ctrl+Clique` em grade multi-célula `W×H` para o Inventário 3 colunas). | `GameHudController` (Minimapa, Bússola com distância, Barras Vida/ManaSkin/Mana/Saturação, Hotbar 1–6, Esquadrão, Chat, Popups `+Éter`), `InventoryScreen`, `GrimoireScreen`, `RunographerScreen` |
| **IA & Navegação** | Nenhuma camada de navegação na engine | **Marco 1 (simples) → Marco 2 (robusto):** `NavigationGraph` / Waypoints de ruas + **NavMesh** (ex: Recast/Detour ou grid hierárquico 2D/3D em `engine/ai/`) para patrulha e perseguição de Inquisidores | `InquisitorAI` (patrulha, perseguição veicular, cerco, ordem de rendição, erguer barreiras) |
| **Scripting / Gameplay** | `IBehavior`, `BehaviorRegistry`, `BehaviorRunner`, `BehaviorComponent` | Expor `BehaviorRegistry` no `arcane_player` e via registro modular para o `arcane_editor` | Todos os behaviors do jogo registrados em `game/behaviors/` |
| **Exportação & AI-Native** | `arcane_player.exe`, `arcane_cli.exe` (`inspect_scene`, `validate_project`, `schema`, `mcp`), `project.json` | Comando `arcane_cli validate_data` (extensível para validar JSONs de Grimórios/Feitiços no CI) | `project.json` apontando para `scenes/vespera_district_01.scene` |

---

## 2. Arquitetura de Pastas e Módulos do Jogo

```text
ArcaneEngine/
├── engine/                          # 100% AGNÓSTICA A JOGO (nunca inclui nada de game/)
│   ├── ai/                          # [EXTENSÃO] WaypointGraph / NavMesh genérico
│   ├── assets/                      # AssetDatabase, AssetWatcher, ProjectConfig
│   ├── core/                        # EngineLoop, IGameApp, EventBus, FlatPool, Profiler
│   ├── input/                       # InputManager (Actions/Axes/FixedLatches)
│   ├── net/                         # [EXTENSÃO Marco 3] Transport UDP/ENet + Snapshot replication
│   ├── scene/                       # Scene, Components, Reflection, Serializer, Schema, Behavior
│   ├── servers/                     # RenderingServer (+Bloom/Fog/Particles), PhysicsServer (+Vehicle/Overlap), AudioServer (+SFX3D)
│   └── ui/                          # HudRenderer (+Anchors, UIImage, UIButton, CustomFont)
│
├── game/                            # CAMADA DO JOGO (Arcane Run / Grimoire Run)
│   ├── CMakeLists.txt               # Alvo estático `arcane_run_game` + executável `arcane_run`
│   ├── app/
│   │   ├── arcane_run_app.h/.cpp    # IGameApp principal: conecta sistemas, registra Behaviors/Components
│   │   └── game_events.h            # Eventos de domínio (SpellCastEvent, AntiMagicNullifyEvent, HeistEvent, BountyEvent)
│   ├── data/
│   │   ├── game_database.h/.cpp     # Carrega JSONs de Grimórios, Feitiços, Runas, Itens, Veículos
│   │   ├── grimoire_types.h         # Structs puras de dados (Attribute, SpellForm, GrimoireDef, SpellDef)
│   │   └── item_types.h             # Itens, Raridade, Slots de Equipamento, Relíquias, Mana Bruta
│   ├── magic/
│   │   ├── magic_system.h/.cpp      # Execução composicional de SpellDef, cooldowns, consumo de mana
│   │   ├── mana_control.h/.cpp      # Mana Skin, Mana Method (modificadores), Mana Zone (domínio)
│   │   ├── anti_magic_system.h/.cpp # Lâminas, detecção e anulação de entidades mágicas / barreiras / zonas
│   │   ├── spell_entity_pool.h/.cpp # FlatPool para projéteis, armadilhas, barreiras, portais e zonas
│   │   └── grimoire_visual.h/.cpp   # Grimório flutuante seguidor + páginas brilhantes + VFX por atributo
│   ├── progression/
│   │   ├── stage_progression.h/.cpp # Estágios 9 -> 0 + Estágio Arcano + Patentes da Ordem + inscrição de páginas
│   │   └── eclipse_cycle.h/.cpp     # Eclipse do Conselho (conversão sazonal preservando Grimórios/Estágio)
│   ├── world/
│   │   ├── role_bounty_system.h/.cpp # Cidadão / Fora-da-Lei (Véu) / Inquisidor + Saturação (1..5) + Bounty
│   │   ├── cloister_seal.h/.cpp     # Claustro de Contenção + Ruptura de Selo ativa (Graus I..III)
│   │   ├── heist_system.h/.cpp      # Empórios, cofres, canalização, Cilindros de Mana Bruta, Selos Abissais
│   │   ├── economy_hideout.h/.cpp   # Éter Marcado vs Purificado, Receptador ($), Banco, Altar de Purificação
│   │   └── vehicle_gameplay.h/.cpp  # Veículos rúnicos, baú/carga, turbo via Reforço, imobilização
│   ├── inventory/
│   │   └── inventory_system.h/.cpp  # Bolsa, Equipamento (Grimório vinculado), Bolso Selado, Baú do Veículo
│   ├── ai/
│   │   └── inquisitor_ai.h/.cpp     # FSM/BT de Inquisidores (patrulha, perseguição, cerco, rendição)
│   ├── ui/
│   │   ├── game_hud.h/.cpp          # HUD de gameplay (Minimapa, Bússola, Barras, Hotbar 1-6, Esquadrão, Chat)
│   │   ├── inventory_ui.h/.cpp      # Tela 3 colunas (Veículo | Bolsa | Equipamento + Bolso Selado)
│   │   └── screens_ui.h/.cpp        # Tela do Grimório/Páginas, Runógrafo (Mana Method), Banner de Ruptura
│   └── behaviors/                   # Behaviors C++ registrados no BehaviorRegistry (Player, Vehicle, Vault, Inquisitor)
│
├── assets/
│   ├── data/
│   │   ├── grimoires/               # fire_3seal.json, wind_3seal.json, gravity_4seal.json, antimagic_5seal.json...
│   │   ├── spells/                  # fireball.json, wind_dash.json, gravity_crush.json, antimagic_cleave.json...
│   │   ├── runes/                   # homing.json, wide_area.json, delayed_blast.json, pierce.json
│   │   ├── items/                   # relics.json, catalysts.json, equipment.json
│   │   └── vehicles/                # runic_coupe.json, inquisition_interceptor.json
│   ├── scenes/                      # vespera_district_01.scene, containment_cloister.scene, grimoire_tower.scene
│   └── prefabs/                     # player_mage.prefab, inquisitor.prefab, runic_car.prefab, mana_vault.prefab
├── editor/                          # arcane_editor (reaproveitado sem lógica de jogo)
├── player/                          # arcane_player (runtime genérico)
└── cli/                             # arcane_cli (inspect_scene, validate_project, schema, mcp)
```

```mermaid
flowchart TD
    Engine["arcane_engine (C++20 / raylib / Jolt)"]
    Game["arcane_run_game (game/)"]
    Data["assets/data/*.json + .scene + .prefab"]
    Editor["arcane_editor"]
    CLI["arcane_cli / MCP"]
    Exec["arcane_run.exe (Jogo Jogável)"]

    Game --> Engine
    Editor --> Engine
    CLI --> Engine
    Exec --> Game
    Exec --> Data
    Editor --> Data
    CLI --> Data
```

---

## 3. Modelagem Detalhada do Sistema de Magia (Black Clover Data-Driven)

### A. Eixos Independentes: Atributo × Forma × Efeitos Modulares

Em vez de `switch(attribute)` espalhado pelo código, todo feitiço é composto por dados em JSON + módulos de execução reutilizáveis (`Delivery` + `Effect[]` + `ManaMethodModifier[]`):

```json
// assets/data/spells/gravity_pin.json
{
  "id": "gravity_pin",
  "displayName": "Grilhão Gravitacional",
  "attribute": "Gravity",
  "form": "Trap",
  "requiredStage": 7,
  "manaCost": 28.0,
  "cooldownSec": 6.5,
  "castTimeSec": 0.25,
  "emissiveColor": [185, 70, 255, 255],
  "delivery": {
    "type": "GroundRuneTrap",
    "range": 14.0,
    "radius": 4.5,
    "durationSec": 18.0,
    "triggerRadius": 3.5
  },
  "effects": [
    { "type": "GravityMultiplier", "value": 4.5, "durationSec": 4.0, "affectsVehicles": true },
    { "type": "Damage", "amount": 22.0 },
    { "type": "Slow", "factor": 0.35, "durationSec": 4.0 }
  ],
  "magicEntityFlags": ["NullifiableByAntiMagic", "AmplifiedByManaZone"],
  "manaMethodSlots": 2,
  "vfxPreset": "vfx_gravity_sigil"
}
```

```json
// assets/data/grimoires/antimagic_5seal.json
{
  "id": "grimoire_antimagic",
  "displayName": "Grimório das Cinco Folhas Corrompidas",
  "attribute": "AntiMagic",
  "seals": 5,
  "isArcaneStage": true,
  "soulbound": true,
  "maxManaOverride": 0.0,
  "allowsManaSkin": false,
  "emissiveColor": [220, 25, 45, 255],
  "pages": [
    { "unlockStage": 9, "spellId": "antimagic_cleave" },
    { "unlockStage": 8, "spellId": "antimagic_deflect_guard" },
    { "unlockStage": 6, "spellId": "antimagic_seal_breaker" },
    { "unlockStage": 3, "spellId": "antimagic_abyssal_dash" }
  ]
}
```

### B. Estruturas de Dados C++ (`game/data/grimoire_types.h`)

- `MagicAttribute`: `Fire`, `Water`, `Wind`, `Gravity`, `Paint`, `Spatial`, `Darkness`, `Chains`, `Light`, `AntiMagic`.
- `SpellForm`: `Attack`, `Creation`, `Trap`, `Reinforcement`, `SealingSupport`.
- `ManaMethodRune`: modificadores acopláveis no **Runógrafo** (`Homing`, `AreaExpand`, `DelayedDetonation`, `Pierce`, `LowCost`, `ChainTrigger`). Um `SpellInstance` na hotbar 1–4 guarda `(spellId, runeIds[0..2])` e calcula os parâmetros finais em tempo de carga (zero alocação em combate!).
- `ManaSkinState`: escudo de absorção ligado à barra azul da HUD (`shieldHp`, `maxShieldHp`, `manaDrainPerSec`, `active`). Ativável com tecla dedicada (ex: `F` ou `Q`). Para `AntiMagic`, substituído por **Guarda de Deflexão** (consumindo stamina e refletindo/anulando projéteis mágicos na janela de bloqueio).
- `ManaZoneState`: desbloqueado no Estágio 2+, projeta uma esfera/cilindro emissivo de raio configurável (ex: 12m). Dentro da zona:
  - Feitiços com flag `AmplifiedByManaZone` recebem bônus de alcance/dano e podem disparar a partir de pontos elevados da borda da zona.
  - Entidades inimigas na escuridão ganham contorno/ping no radar.

### C. Regra Limpa de Anulação da Anti-Magia (Sem Acoplamento Sujo)

Toda entidade mágica ativa (projétil, barreira de Criação, armadilha rúnica, portal Espacial, selo de cofre ou `ManaZone`) registra no `SpellEntityPool` um componente leve `MagicConstructTag`:

```cpp
struct MagicConstructTag {
    uint32_t poolHandle = 0;
    uint32_t ownerEntityId = 0;
    uint8_t magicTier = 1;           // 1..10 (relacionado ao Estágio do conjurador)
    bool nullifiable = true;         // se pode ser cortada/dissipada por Anti-Magia
    bool isAbyssalSeal = false;      // exige Estágio Arcano (Anti-Magia / Escuridão / Espacial)
    Color emissiveColor{255,255,255,255};
};
```

- **Como o corte de Anti-Magia funciona no ECS + Jolt:**
  1. Ao atacar com `antimagic_cleave`, a Lâmina de Anti-Magia (anexada à mão via `BoneAttachment` + `Collider` `Hitbox` em camada `AntiMagicHitbox`) ativa seu volume de corte por `0.18s` (ou executa um `OverlapBox` no arco frontal).
  2. Qualquer entidade atingida que possua `MagicConstructTag` com `nullifiable == true` gera um `AntiMagicNullifyEvent{attacker, targetMagicEntity}` no `EventBus`.
  3. O `MagicSystem` / `HeistVaultSystem` assina `AntiMagicNullifyEvent`:
     - **Projétil inimigo:** destruído no ar com explosão de faíscas carmesim/pretas (ou refletido se em modo Deflexão!).
     - **Barreira / Armadilha / Mana Zone:** dissipada imediatamente, abrindo caminho para o esquadrão.
     - **Selo de Cofre / Selo Abissal:** acelera drasticamente a quebra ou rompe selos imunes a magia comum.
     - **Jogador/Inquisidor com `ManaSkin` ativo:** quebra o escudo azul com dano bônus de quebra de postura.

### D. Grimório Flutuante e VFX Luminosos
- Entidade filha (ou seguidora com amortecimento suave em `LateUpdate`) posicionada ao lado do ombro direito do personagem, usando `SkinnedMeshRenderer`/`MeshRenderer` com material emissivo na cor do atributo + 1 `LightComponent (Point)` de baixo alcance (`range = 3.5m`) iluminando o rosto/roupa do mago na chuva escura de Vespera.
- Durante conjuração: o Grimório abre/vira páginas (animação dedicada), projeta um **círculo rúnico emissivo** no ponto de disparo/solo e spawna partículas do `FlatPool` (zero `new`/`delete`).

---

## 4. Modelagem dos Demais Sistemas de Gameplay

### A. Progressão Permanente (Sem "Anos de Prisão")
- **Estágios de Magia (`Estágio 9 → Estágio 0`):**
  - Alimentado por **Essência de Mana** (obtida ao purificar/vender saque, completar assaltos e romper selos).
  - Tabela de desbloqueios:
    - **Estágio 9–8:** Páginas básicas (Ataque + Criação/Mobilidade), *Mana Skin* (Estágio 8).
    - **Estágio 7–5:** Páginas de *Trap Magic* e *Reinforcement*, *Mana Method* no Runógrafo (1→2 slots de runa), acesso a cofres Nível 2.
    - **Estágio 4–2:** 3 slots de *Mana Method*, *Mana Zone* (Estágio 2), veículos rúnicos pesados.
    - **Estágio 1–0:** Maestria máxima de reserva/controle de mana e feitiços assinatura.
  - **Estágio Arcano (*Arcane Stage*):** Classificação lateral para Grimórios anômalos (`Anti-Magia`, `Escuridão`, `Espacial`) — único capaz de violar **Selos Abissais** de cofres lendários.
- **Patentes da Ordem (Trilha Paralela de Inquisidor):**
  - `Iniciado → Sentinela → Caçador do Selo → Inquisidor-Chefe` — desbloqueia viaturas interceptoras, feitiços de **Correntes/Selamento** mais fortes, barreiras rúnicas de bloqueio de ponte e maior % de comissão sobre confiscos.

### B. Papéis, Saturação de Mana, Rendição e Claustro de Contenção
- **3 Papéis Dinâmicos:**
  - **Cidadão (Sem Véu):** Zona segura/reconhecimento; acessa Torre dos Grimórios, Banco e Lojas; PvP desabilitado.
  - **Fora-da-Lei (Véu/Máscara Rúnica ativado):** Pode assaltar empórios, extrair **Cilindros de Mana Bruta**, atacar rivais e enfrentar Inquisidores.
  - **Inquisidor do Selo:** Assume turno na Bastilha (equipamento e viatura emprestados), persegue Foras-da-Lei com Saturação/Bounty e confisca cargas.
- **Saturação de Mana (`lvl.1` a `lvl.5`) e Bounty:**
  - Cada roubo/extração na mesma incursão eleva o nível de Saturação (`+25%`, `+50%`, `+100%`, `+150%`, `+200%` de Éter e Essência).
  - A partir do **Nível 3 (`lvl.3 +100%`)**, o jogador emite pulsos luminosos visíveis no minimapa dos Inquisidores e recebe uma **Recompensa (Bounty)** proporcional ao saque.
- **Rendição vs. Morte & Claustro de Contenção (Ruptura de Selo Ativa):**
  - **Rendir-se (Mãos ao Alto):** Perde apenas o saque na bolsa/mãos (preserva equipamentos e catalisadores) e entra no **Claustro de Contenção** com **Bracelete Anti-Magia — Selo Grau I** (ruptura rápida: `1/3` a `3/3` runas no salão).
  - **Morrer em combate:** Perde tudo fora do **Bolso Selado** e do **Grimório vinculado à alma**; renasce no Claustro com **Selo Grau II ou III** (ou na Torre dos Grimórios se Cidadão).
  - **Ruptura de Selo (Gameplay Ativo — ZERO timer passivo):**
    1. Coletar fragmentos de mana residual nos cantos do salão escuro;
    2. Sobrecarregar um pilar de contenção (solo ou cooperando com outros detentos); ou
    3. Pagar fiança/catalisador com Éter purificado no NPC **Runógrafo**.

### C. Inventário 3 Colunas (Grade Multi-Célula `W×H`), Veículos, Assaltos, Economia e Eclipse
- **Inventário 3 Colunas (`TAB` — fiel à Imagem 5):**
  - **Itens com tamanho em células (`gridW × gridH`):** itens comuns ocupam `1×1` (anéis, frascos, fragmentos), catalisadores/reliquias `1×2` ou `2×2` (com gradiente luminoso de raridade no fundo: Comum/Verde/Azul/Roxo/Carmesim Abissal) + empilhamento (`stackCount`).
  1. **Esquerda (Contexto — Veículo Rúnico / Baú / Cofre):** Cabeçalho com nome do veículo + valor total em Éter; abas **`BAÚ [N]`** e **`CARGA [N]`** (Cilindros de Mana Bruta); grade `6×8`; rodapé com dono e botão **`[E] PEGAR TUDO`**.
  2. **Centro (`BOLSA`):** Cabeçalho `BOLSA` + valor total carregado; grade `6×8`; rodapé **`[CTRL] TRANSFERÊNCIA RÁPIDA`** e atalho inferior **`[H] ENTREGAS / EXTRAÇÕES`**.
  3. **Direita (`EQUIPAMENTO` + `BOLSO SELADO`):**
     - Topo: 2 slots horizontais largos (**Grimório Vinculado** + **Foco/Arma Canalizadora**) + 2 slots quadrados (**Manto/Armadura** + **Mochila**).
     - Base (`BOLSO SELADO`): ícone do bolso + **grade `2×2` (4 slots protegidos contra perda ao morrer)** + rodapé **`[ESC] FECHAR`**.
- **Veículos Rúnicos:**
  - `JPH::VehicleConstraint` com direção responsiva arcade-tática, trilhos emissivos que brilham mais com **Magia de Reforço (Turbo Rúnico)**, porta-malas acessível por trás (`[E]`) e vulnerabilidade a **Gravidade** (prende no chão) e **Correntes** (desacelera).
- **Assaltos & Economia:**
  - Assaltar um empório exige romper a tranca/selo (Fogo derrete, Anti-Magia dissipa, Selamento destranca) e canalizar (`CANALIZANDO...`) com timer de alarme visível (`02:46`) para extrair **Cilindros de Mana Bruta** até o porta-malas do veículo.
  - **Éter Marcado pelo Selo:** venda imediata com taxa reduzida nos **Receptadores (`$`)** ou purificação com lucro máximo (100%) no **Altar de Purificação** do Esconderijo do jogador (onde o jogador posiciona armadilhas *Trap Magic* contra invasores).
- **Eclipse do Conselho (Ciclo Sazonal):**
  - Contagem exibida no chat global (`Eclipse do Conselho em 3h`). Ao ocorrer, reseta bases e estoques físicos da temporada convertendo o patrimônio em bônus de Essência e cosméticos rúnicos — **Grimórios, Estágio de Magia e páginas inscritas são 100% permanentes**.

### D. IA de Inquisidores e Caminho para Multiplayer
- **Marco 1–2 (Singleplayer / Bots Autônomos):** `InquisitorAI` com FSM (`Patrol` → `InvestigatePulse` → `VehiclePursuit` → `FootChase` → `SurroundAndDemandSurrender` → `CombatCast`). Usa WaypointGraph nas ruas de Vespera para viaturas e navegação local para combate a pé.
- **Marco 3 (Multiplayer Autoritativo):** Modelo **Cliente-Servidor** (servidor autoritativo para física, hitboxes, inventário, transações e disparos de feitiços; predição local para `CharacterController` e veículos + interpolação de snapshots para entidades remotas).

---

## 5. Especificação de Interface (HUD Dark Translúcida e Telas — Baseada nas 5 Referências)

Estética unificada em **vidro escuro translúcido (`rgba(14, 16, 22, 0.80)`)**, tipografia condensada limpa, bordas finas metálicas/rúnicas e acentos neon na cor do Grimório ativo (sem boxes pesados atrás da bússola e do chat, preservando máxima visibilidade do mundo 3D):

| Tela / Região | Referência | Elementos e Comportamento |
| :--- | :--- | :--- |
| **Topo-Esquerdo** | Img 1–5 | **Minimapa quadrado escuro** (ruas de Vespera, seta do jogador, `$` Receptador, cofres verdes, garagem/veículo, pulsos de Saturação e **borda vermelha pulsante** em assalto/perseguição) + telemetria acima: `FPS: 60  PING: 40MS  LOSS: 0%`. |
| **Topo-Centro** | Img 1–5 | **Bússola horizontal limpa** (`330  345  N  15  30  NE...`) com marcador de distância ao objetivo (`52 m` na Img 5). No Claustro (Img 2), banner inclinado escuro logo abaixo: **`SELO DE CONTENÇÃO — GRAU I  \|  RUNAS: 1/3`**. |
| **Topo-Direito** | Img 3 | Pill escuro com **Saldo de Éter Purificado** (`79.900`) + Estágio atual (`Estágio 7`) + Papel ativo. |
| **Inferior-Esquerdo** | Img 1 / 4 | **Barra do Jogador:** Nome + barra fina branca (**Vida**) + barra fina azul-ciano (**Mana Skin**) + barra de **Mana**; imediatamente à direita: badges circulares **`[J]` Véu/Papel**, **`lvl.3`** com pills **`+100%` `+100%`** (Éter/Essência) e **Caveira de Bounty** com contador. Acima: **Lista do Esquadrão** (até 3 magos com bolinhas coloridas, coroa do líder e mini-barras) e **Chat sem caixa** (`17:42 Eclipse do Conselho em 3h` em vermelho, capturas em âmbar). |
| **Inferior-Direito** | Img 1 / 3 | **Hotbar assimétrica 1–6:** 2 slots largos (`1`, `2` — feitiços principais do Grimório) + 4 slots compactos (`3`, `4` — feitiços táticos/armadilha; `5`, `6` — poções/catalisadores) + ícone **`[TAB]` Bolsa**. Na borda direita acima: 2 micro-atalhos verticais (`[B]` Grimório/Emotes, `[K]` Ajuda/Estágios). Acima: **Popups flutuantes** (`+1.766 Éter`, `+1 Essência`). |
| **Centro & Mundo 3D→2D** | Img 2 / 3 / 4 | **Marcadores projetados em tela:** losango amarelo **`!`** de objetivo, ícone flutuante sobre o NPC **Runógrafo**, nomes de jogadores/detentos, timer flutuante **`02:46`** sobre os Cilindros de Mana Bruta, card de interação **`CILINDROS DE MANA BRUTA \| [E] Pegar Carga`**, barra **`CANALIZANDO...`** e botão inferior central **`[Q]` Render-se / Ordem de Rendição**. |
| **Inventário (`TAB`)** | Img 5 | **3 Colunas Translúcidas com Grade `6×8` multi-célula (`W×H`):** Veículo (`BAÚ`/`CARGA` + `[E] PEGAR TUDO`) \| `BOLSA` (`[CTRL]` transferência rápida) \| `EQUIPAMENTO` (2 slots largos Grimório/Foco + 2 médios Manto/Mochila) + `BOLSO SELADO` (`2×2` protegido + `[ESC] FECHAR`). |
| **Tela do Grimório (`B`)** | Novo | Livro aberto em destaque mostrando Selos (3/4/5), Estágio atual, páginas inscritas, páginas em branco (próximo Estágio) e slots de *Mana Method* por feitiço. |
| **Runógrafo (NPC)** | Img 2 | Interface de acoplamento de **Runas (*Mana Method*)** nas páginas do Grimório + cosméticos rúnicos/cores de aura + opção de fiança no Claustro. |

---

## 6. Pipeline Visual e de Assets no Arcane Editor

1. **Iluminação Noturna & Contraste Emissivo (`RenderingServer`):**
   - `SkyClearColor` escuro (`{10, 12, 20, 255}`), neblina baixa azul-ardósia escura (`vec3(0.06, 0.08, 0.14)`), luz direcional lunar fria de baixa intensidade (`intensity = 0.35`, cor azulada) para manter a silhueta legível sem clarear demais a cidade.
   - Postes de rua, vitrines de empórios, trilhos de veículos e magias usam **Point Lights dinâmicas (com culling por distância)** + **pass Emissive + Bloom** para criar o contraste assinatura (cidade sombria × magia vibrante).
2. **Personagens Modulares + Grimório Flutuante:**
   - Base corporal (`SkinnedMeshRenderer` com `autoMaskCovered = true`) + roupas modulares (`skeletonSource` apontando para o corpo) + arma/cajado/lâmina de Anti-Magia via `BoneAttachment` (`hand_r`) + entidade filha `GrimoireAnchor` com luz pontual emissiva.
3. **Cenário Modular com Imã + Prefabs + Layout de Referência:**
   - **Ruas de Vespera (Img 1 & 3):** Quarteirões gótico-industriais com **rampas e desníveis** (inspirados na obra da Img 1) para saltos táticos em perseguições veiculares, vitrines iluminadas de empórios (Img 3) e pisos montados sob entidade pai com `Collider (shape = Mesh)` aproveitando o **encaixe magnético automático** do `arcane_editor`.
   - **Claustro de Contenção (Img 2):** Átrio gótico amplo de **2 andares** com passarelas/celas no pavimento superior, pilares centrais de contenção, mesas/bancos e o NPC **Runógrafo** em destaque junto à coluna esquerda com ícone flutuante 3D→2D.
   - **Câmera 3ª Pessoa Sobre o Ombro (Img 3):** Offset lateral direito suave na mira de feitiços, com transição fluida para câmera traseira dinâmica ao entrar no veículo rúnico (Img 1).
   - Blocos reutilizáveis salvos como `.prefab` (`street_block.prefab`, `mana_vault_shop.prefab`, `runic_vehicle.prefab`, `inquisitor_unit.prefab`) e validados continuamente via `arcane_cli validate_project`.

---

## 7. Roadmap Detalhado por Marcos e Sprints

### Marco 1 — Fundação Dark + Vertical Slice Jogável (Sprints 1–4)
**Objetivo:** 1 distrito noturno/chuvoso de Vespera totalmente jogável em `arcane_run.exe`, validando o contraste dark+magia, 4 atributos distintos (incluindo Anti-Magia), veículo, assalto e perseguição.

- **Sprint 1 — Extensões Visuais e de Física na Engine (`engine/`):**
  - `RenderingServer`: fog/ambiente configurável, seleção automática das 8 Point Lights mais próximas, pass Emissive + Bloom 2-pass blur, `ParticleSystem` com `FlatPool` (partículas + chuva + círculos rúnicos).
  - `PhysicsServer`: `OverlapSphere` / `OverlapBox`, `AddImpulse`/`SetLinearVelocity`, `VehicleComponent` (`JPH::VehicleConstraint`).
  - `HudRenderer`: âncoras responsivas, `UIImage`, fontes `.ttf` e `UIButton` (interação de mouse).
  - **DoD:** Testes headless em `arcane_tests` passando + cena de teste noturna rodando a 60+ FPS com luzes pontuais e bloom visíveis no `arcane_editor`.
- **Sprint 2 — Movimentação 3ª Pessoa + Sistema de Magia Data-Driven (4 Atributos):**
  - Criar módulo `game/` (`arcane_run.exe`), câmera 3ª pessoa sobre o ombro, `CharacterController` jogável (WASD, corrida, pulo).
  - Implementar `GameDataLoader`, `MagicSystem`, `SpellEntityPool`, `ManaSkin`, `AntiMagicSystem` e Grimório flutuante.
  - Dados JSON + VFX para **4 atributos iniciais:** **Fogo**, **Vento**, **Gravidade** e **Anti-Magia** (provando desde o início conjuração à distância, manipulação física e corte/anulação melee!).
  - **DoD:** Jogador troca entre os 4 Grimórios, ativa *Mana Skin*, lança feitiços da Hotbar 1–4 com luzes/partículas emissivas e corta projéteis/barreiras no ar com Anti-Magia.
- **Sprint 3 — Veículo Rúnico, Assalto com Canalização e Inventário 3 Colunas:**
  - Implementar 1 veículo rúnico dirigível (entrar/sair `[E]`, turbo com *Reinforcement*, porta-malas `BAÚ`/`CARGA`).
  - Implementar 1 Empório/Cofre assaltável com quebra de selo, barra `CANALIZANDO...`, timer flutuante e **Cilindro de Mana Bruta** carregável até o porta-malas.
  - Implementar alternância **Cidadão ↔ Fora-da-Lei (Véu)**, **HUD Dark Translúcida** completa e **Inventário 3 Colunas (`TAB`)** com `Bolso Selado` e `CTRL` transferência rápida.
  - **DoD:** Loop completo jogável: ativar Véu → arrombar cofre → extrair cilindro → guardar no veículo → transferir itens no inventário 3 colunas.
- **Sprint 4 — IA de Inquisidores, Perseguição, Rendição e Entrega do Vertical Slice:**
  - `InquisitorAI` (viatura + perseguição a pé + feitiços de contenção + ordem de rendição `[G]`).
  - Minimapa funcional com pulsos de alerta e popups `+Éter`.
  - **DoD (Marco 1):** `arcane_run.exe` compilável e jogável de ponta a ponta em 1 distrito sombrio de Vespera; `arcane_cli validate_project` retorna 0 erros; frame time < 16.6 ms (60+ FPS).

---

### Marco 2 — Claustro, Estágios 9→0, Runógrafo (*Mana Method*) e Novos Grimórios (Sprints 5–7)
- **Sprint 5 — Claustro de Contenção & Torre dos Grimórios (Hub Seguro):**
  - Cena `containment_cloister.scene` com **Ruptura de Selo ativa (Graus I–III)** (fragmentos de mana + pilar de contenção + fiança), banner `SELO DE CONTENÇÃO — GRAU I | RUNAS: X/3`.
  - Cena `grimoire_tower.scene` para troca de Grimórios, Banco e customização modular de roupas (`SkinnedMeshRenderer` + `BoneAttachment`).
- **Sprint 6 — Progressão Permanente (Estágios 9→0) & Runógrafo (*Mana Method*):**
  - Ganho de **Essência de Mana**, inscrição automática de novas páginas no Grimório, Tela do Grimório (`B`) e NPC **Runógrafo** para equipar runas (*Homing*, *AreaExpand*, *Delayed*, *Pierce*).
  - **Saturação de Mana (1–5)** com multiplicadores de lucro e Bounty no radar.
- **Sprint 7 — Expansão de Atributos & Economia de Rua:**
  - Novos Grimórios 100% via dados + módulos de efeito: **Pintura** (barreiras/armadilhas neon), **Água** (empurrão/armadura líquida), **Espacial** (portais curtos de fuga) e **Correntes** (captura).
  - Receptadores (`$`) espalhados por Vespera + venda de Éter Marcado.
  - **DoD (Marco 2):** Progressão persistente em arquivo de save local (Estágio 9→0 + Grimórios + Runas), ciclo captura → Claustro → Ruptura de Selo → retorno a Vespera funcionando sem erros.

---

### Marco 3 — *Mana Zone*, Esconderijo, Esquadrão e Multiplayer (Sprints 8–10)
- **Sprint 8 — *Mana Zone* & Esconderijo com Altar de Purificação:**
  - Domínio luminoso de *Mana Zone* (Estágio 2+) amplificando feitiços e revelando alvos no escuro.
  - Terreno/Esconderijo com **Altar de Purificação** (converte Éter Marcado em 100% de lucro ao longo do tempo) e posicionamento persistente de *Trap Magic* defensivas.
- **Sprint 9 — Camada de Rede Cliente-Servidor (`engine/net/`):**
  - Transporte UDP confiável/não-confiável (ex: ENet ou GameNetworkingSockets via `FetchContent`), replicação de snapshots, predição de movimento e validação autoritativa de feitiços/inventário.
- **Sprint 10 — Esquadrão (até 3) & Turno Jogável de Inquisidor:**
  - Sistema de Esquadrão (HUD de grupo, fogo amigo desabilitado, divisão de Essência/Éter) e turno de **Inquisidor do Selo** na Bastilha com progressão de **Patentes da Ordem** e barreiras rúnicas nas pontes.
  - **DoD (Marco 3):** 2+ clientes conectados em servidor local realizando assalto em esquadrão contra jogador Inquisidor, com purificação no Esconderijo e chat sincronizado.

---

### Marco 4 — Estágio Arcano, Eclipse do Conselho e Polimento (Sprints 11–12)
- **Sprint 11 — Assaltos Lendários (Selos Abissais) & Eclipse do Conselho:**
  - Cofres de alta segurança exigindo **Estágio Arcano** (Anti-Magia / Escuridão / Espacial) para romper Selos Abissais.
  - Ciclo sazonal **Eclipse do Conselho** com contagem regressiva no chat e conversão de estoque físico em Essência/cosméticos preservando Grimórios e Estágio.
- **Sprint 12 — Áudio Espacial Completo, Otimização e Empacotamento:**
  - Pool de SFX 3D espaciais, otimização de frame budget (60+ FPS com múltiplas magias, chuva, bloom e luzes dinâmicas via `Profiler`), validação completa com `arcane_cli` e empacotamento standalone.
  - **DoD (Marco 4):** Build final standalone limpa, zero memory leaks/alocações no hot path, todos os testes `ctest` + `arcane_cli validate_project` aprovados.

---

## 8. Riscos Técnicos e Decisões em Aberto

> [!WARNING]
> **Os 5 maiores riscos técnicos específicos da ArcaneEngine neste projeto:**

1. **Performance de Bloom + Múltiplas Luzes Dinâmicas no OpenGL 3.3 (raylib):**
   - *Risco:* O `kToonFragmentShader` hoje suporta 8 Point Lights fixas e não tem HDR/Bloom. Em cenas de combate com 3 jogadores + viaturas + postes + projéteis brilhantes, exceder 8 luzes ou rodar blur full-res derrubará o FPS.
   - *Mitigação:* Implementar **light culling por distância/intensidade** na CPU (selecionar as 8 luzes mais relevantes por frame, sem alocação), rodar o **Bloom em meia/um quarto de resolução** (`vpW/2 × vpH/2` ping-pong Gaussian blur) e usar **geometria emissiva pura** (sem Point Light) para projéteis menores/partículas.
2. **Física Veicular (`JPH::VehicleConstraint`) vs. Interação com Magias (Gravidade / Barreiras):**
   - *Risco:* Veículos físicos em alta velocidade podem tunelar contra barreiras de *Creation Magic* invocadas de repente ou capotar de forma frustrante sob *GravityMultiplier*.
   - *Mitigação:* Ativar CCD (`EMotionQuality::LinearCast`) nos veículos, usar centro de massa rebaixado (`OffsetCenterOfMassShape`) e aplicar **Gravidade** via aumento controlado de `downforce`/damping linear em vez de esmagamento brusco de suspensão.
3. **Interação de Anti-Magia e Efeitos Espaciais/Gravidade em Multiplayer (Marco 3):**
   - *Risco:* Cortar um projétil no ar com Anti-Magia ou atravessar um Portal Espacial exige baixa latência percebida sem dessincronizar o servidor.
   - *Mitigação:* Toda entidade mágica tem `netId` determinístico; o cliente exibe feedback visual imediato (faísca/som) e o servidor confirma a anulação com janela generosa de *lag compensation* (100–150 ms) para cortes melee de Anti-Magia.
4. **Animação de Combate em Movimento (`Animator` atual sem blend/camadas):**
   - *Risco:* Hoje `UpdateSkinnedModel` aplica apenas 1 clip por vez ao esqueleto inteiro — conjurar um feitiço enquanto corre congelaria as pernas ou cortaria o passo.
   - *Mitigação:* No Marco 1 (Sprint 2), estender `RenderingServer::UpdateSkinnedModel` com **blend simples de 2 poses + máscara de tronco superior** (ossos abaixo de `spine_01` usam `Run_Loop`, acima usam `Cast`/`Slash`).
5. **UI Complexa (Inventário 3 Colunas, Drag-and-Drop, Minimapa) sem ImGui no Jogo:**
   - *Risco:* O `HudRenderer` atual só desenha painéis/barras/textos estáticos.
   - *Mitigação:* Estender `engine/ui/` com layout por âncoras, hit-testing de mouse (`UIButton` / `UISlot`), `UIImage` e render-to-texture ortográfico top-down para o minimapa (atualizado a 10–15 Hz para custo quase zero).

### Decisões em Aberto para Sua Aprovação

> [!IMPORTANT]
> Antes de iniciarmos o código do **Marco 1 — Sprint 1**, confirme estas 3 decisões rápidas:
> 1. **Nome oficial do projeto e executável:** preferimos **`Arcane Run`** (`arcane_run.exe`) ou **`Grimoire Run`** (`grimoire_run.exe`)?
> 2. **4 Atributos do Marco 1:** está aprovado começar o Vertical Slice com **Fogo, Vento, Gravidade e Anti-Magia** (validando desde o dia 1 ataque, mobilidade, física/veículo e anulação melee)?
> 3. **Persistência do arquivo do plano no repositório:** após sua aprovação, devo salvar uma cópia deste `GAME_DEV_PLAN.md` também na raiz do repositório (`r:\Dev\ArcaneEngine\GAME_DEV_PLAN.md`) e iniciar imediatamente a **Sprint 1 (Extensões Visuais Dark/Emissive/Bloom + Overlap/Vehicle + HUD Interativa na Engine)**?
