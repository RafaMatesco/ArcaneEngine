Etapa 1 — Refinamento de Cena e Prefabs (Base de Produção)
Referência de Entidade na Reflexão (PropType::EntityRef): Necessário para qualquer componente apontar para outra entidade da cena (ex: roupa apontando para o personagem dono do esqueleto, câmera seguindo o player) e sobreviver a Save/Load e Undo/Redo.

Sistema de Prefabs (.prefab): Salvar qualquer subárvore da Scene como asset reutilizável (JSON com GUID) e instanciar na cena mantendo vínculo opcional com o original.

Gestão de Assets no Editor: Menu de contexto no Asset Browser para renomear e deletar pastas/assets (movendo/removendo .meta e bundles .gltf juntos).

Etapa 2 — Animação, Esqueleto, Roupas Modulares e Bone Sockets
Resolve diretamente o problema do personagem 3D + roupa.

Componentes na Engine (engine/scene/components.h):

Animator: AssetGuid animationSet, std::string currentClip, float speed, bool loop, bool playing, lista de transições/estados.

SkinnedMeshRenderer: AssetGuid model, Entity skeletonSource (se vazio, usa o próprio esqueleto; se apontar para o personagem, compartilha a pose dos ossos em tempo real via remapeamento por nome já existente em RenderingServer!).

BoneAttachment (Bone Socket): Entity targetEntity, std::string boneName, Vector3 offsetPos, Vector3 offsetRotDeg, Vector3 offsetScale — resolve armas, capacetes, mochilas e escudos rígidos.

Integração no Editor: Preview de animação rodando no Viewport (inclusive em modo Editing com scrubber de timeline) e lista dropdown dos nomes de ossos do modelo no Inspector do BoneAttachment.

Etapa 3 — Física 3D, Gravidade, Character Controller e Hitbox/Hurtbox
Motor de Física atrás de um PhysicsServer: Encapsular Jolt Physics (recomendado em C++20/CMake: moderno, determinístico, MIT, sem dependências pesadas) mantendo engine/servers/physics_queries.h retrocompatível.

Componentes Físicos:

RigidBody: tipo (Static, Kinematic, Dynamic), massa, gravityScale, linearDamping, trava de rotação por eixo.

Collider: formato (Box, Sphere, Capsule, Mesh), tamanho/raio, offset, isTrigger (sensor sem repulsão).

CharacterController: cápsula cinemática com gravidade configurável, detecção de chão (grounded), subida de degraus e inclinação máxima de rampas.

Sistema de Hitbox / Hurtbox:

CollisionLayer e CollisionMask (bitmask 32-bit com nomes editáveis no projeto).

Volumes Trigger anexáveis via BoneAttachment (ex: hitbox da espada seguindo a mão) + visualização wireframe colorida no Editor via DebugDraw (verde = collider, vermelho = hitbox, azul = hurtbox) + eventos disparados no EventBus (CollisionEnterEvent, TriggerEnterEvent).

Etapa 4 — Câmeras de Jogo, Áudio como Componente, Iluminação e UI In-Game
Componentes de Mundo:

CameraComponent: fovy, isMain, nearClip/farClip (no modo Play, o Viewport alterna para a câmera principal da cena).

AudioSource / AudioListener: ligar diretamente no AudioServer existente (play on start, loop, volume, atenuação por distância).

LightComponent: Direcional/Point com atualização de uniforms no shader do RenderingServer (evoluindo o toon shader fixo atual).

Scripting / Comportamentos de Gameplay:

Opção C++ nativo (zero overhead): Registro de Behavior / sistemas de jogo via plugin/factory ligada ao TypeRegistry (mantendo a fronteira Engine vs. Game 100% íntegra).

Opção Script embarcado (Lua / Sol2): Se quiser que o editor crie jogos completos sem recompilar C++ — além de ser muito fácil para agentes de IA locais escreverem e testarem lógica rapidamente.

UI In-Game (HUD): Componentes de Canvas/Panel/Text/Bar separados do ImGui do Editor.

Etapa 5 — Exportação de Jogo e Interface AI-Native (Para seu Agente Local)
Runtime Standalone (arcane_player): Executável enxuto sem ImGui que carrega um project.json (cena inicial, camadas de colisão, bindings de input) + pasta assets/ empacotada.

CLI / Servidor MCP da Engine (arcane_cli):

inspect_scene: retorna resumo compacto da árvore de entidades, componentes e assets (economiza tokens da IA local).

validate_project: carrega todas as .scene em modo headless (como seu arcane_tests) e reporta GUIDs quebrados, referências inválidas e ossos inexistentes.

JSON Schema gerado automaticamente do TypeRegistry: permite ao agente de IA local editar .scene e .prefab com 100% de precisão sintática.