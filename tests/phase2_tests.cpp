#include "engine/assets/asset_database.h"
#include "engine/assets/asset_watcher.h"
#include "engine/assets/project_config.h"
#include "engine/core/command_queue.h"
#include "engine/net/net_transport.h"
#include "engine/platform/file_io.h"
#include "engine/scene/behavior.h"
#include "engine/scene/components.h"
#include "engine/scene/scene_schema.h"
#include "engine/scene/scene_serializer.h"
#include "engine/servers/audio_server.h"
#include "engine/servers/physics_server.h"
#include "engine/servers/rendering_server.h"
#include "engine/ui/hud_renderer.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

namespace fs = std::filesystem;
using namespace engine;

static int g_failures = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::printf("FALHOU %s:%d  %s\n", __FILE__, __LINE__, #cond);            \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

// Componente de "jogo" fictício, só para provar que a engine serializa tipos
// externos.
struct Health {
  int hp = 10;
  float regen = 0.5f;
  std::string label = "x";
};

static void TestSceneLifecycle() {
  Scene s;
  Entity a = s.Create("a");
  Entity b = s.Create("b");
  Entity c = s.Create("c");
  s.Add<Transform3D>(a, Transform3D{{1, 0, 0}, {}, {1, 1, 1}});
  s.Add<Transform3D>(b, Transform3D{{2, 0, 0}, {}, {1, 1, 1}});
  s.Add<Transform3D>(c, Transform3D{{3, 0, 0}, {}, {1, 1, 1}});

  s.Destroy(a);
  CHECK(s.IsAlive(a)); // adiado
  s.FlushDestroyed();
  CHECK(!s.IsAlive(a));
  CHECK(s.Count() == 2);
  CHECK(s.Get<Transform3D>(a) == nullptr);
  // swap-and-pop não pode corromper os sobreviventes
  CHECK(s.Get<Transform3D>(b) && s.Get<Transform3D>(b)->position.x == 2);
  CHECK(s.Get<Transform3D>(c) && s.Get<Transform3D>(c)->position.x == 3);

  Entity d = s.Create("d"); // reaproveita o slot de 'a' com outra geração
  CHECK(d.index == a.index && d.generation != a.generation);
  CHECK(!s.IsAlive(a) && s.IsAlive(d));
  CHECK(s.Get<Transform3D>(d) ==
        nullptr); // sem componentes herdados do dono anterior

  s.Destroy(b);
  s.Destroy(b); // duplicado
  s.FlushDestroyed();
  CHECK(s.Count() == 2);

  int visited = 0;
  s.ForEach<Transform3D>([&](Entity, Transform3D &) { ++visited; });
  CHECK(visited == 1);

  s.Clear();
  CHECK(s.Count() == 0 && !s.IsAlive(c) && !s.IsAlive(d));
}

static void TestSerializer() {
  TypeRegistry reg;
  RegisterBuiltinComponents(reg);
  reg.Register<Health>("Health")
      .AddInt("hp", &Health::hp, 0, 100)
      .AddFloat("regen", &Health::regen)
      .AddString("label", &Health::label);

  Scene src;
  Entity e = src.Create("hero");
  src.Add<Transform3D>(e,
                       Transform3D{{1.5f, 2.0f, -3.0f}, {0, 90, 0}, {2, 2, 2}});
  src.Add<MeshRenderer>(e, MeshRenderer{AssetGuid{0xABCDEF0123456789ull},
                                        ::Color{10, 20, 30, 255}, false});
  src.Add<Health>(e, Health{42, 1.25f, "olá"});
  Entity empty = src.Create("vazio");
  (void)empty;

  const std::string text = SceneSerializer::ToJson(src, reg);

  Scene dst;
  dst.Create("lixo"); // deve ser substituído
  SceneLoadResult r = SceneSerializer::FromJson(dst, reg, text);
  CHECK(r.ok && r.warnings.empty() && r.entities == 2 && dst.Count() == 2);

  Entity hero;
  dst.ForEachEntity([&](Entity x) {
    if (dst.Name(x) == "hero")
      hero = x;
  });
  CHECK(hero.IsValid());
  const Transform3D *t = dst.Get<Transform3D>(hero);
  CHECK(t && t->position.z == -3.0f && t->rotationDeg.y == 90.0f &&
        t->scale.x == 2.0f);
  const MeshRenderer *m = dst.Get<MeshRenderer>(hero);
  CHECK(m && m->model.value == 0xABCDEF0123456789ull && m->tint.g == 20 &&
        !m->visible);
  const Health *h = dst.Get<Health>(hero);
  CHECK(h && h->hp == 42 && h->regen == 1.25f && h->label == "olá");

  // round-trip estável (determinismo do formato)
  CHECK(SceneSerializer::ToJson(dst, reg) == text);

  // Tolerância: componente/propriedade desconhecidos e tipo errado viram
  // warnings, não falha.
  const char *tolerant = R"({"version":1,"entities":[{"name":"x","components":{
        "Fantasma":{"a":1},"Health":{"hp":"texto","novo":3,"regen":2.0}}}]})";
  Scene tol;
  SceneLoadResult rt = SceneSerializer::FromJson(tol, reg, tolerant);
  CHECK(rt.ok && rt.warnings.size() == 3);
  Entity tx;
  tol.ForEachEntity([&](Entity x) { tx = x; });
  CHECK(tol.Get<Health>(tx) && tol.Get<Health>(tx)->hp == 10 &&
        tol.Get<Health>(tx)->regen == 2.0f);

  // Transacional: JSON inválido NÃO altera a cena.
  Scene keep;
  keep.Create("intacta");
  CHECK(!SceneSerializer::FromJson(keep, reg, "{ quebrado").ok);
  CHECK(!SceneSerializer::FromJson(keep, reg, R"({"version":1,"entities":[1]})")
             .ok);
  CHECK(!SceneSerializer::FromJson(keep, reg, R"({"version":99,"entities":[]})")
             .ok);
  CHECK(keep.Count() == 1);
}

static void TestAtomicIO(const fs::path &dir) {
  TypeRegistry reg;
  RegisterBuiltinComponents(reg);
  Scene s;
  s.Add<Transform3D>(s.Create("n"), Transform3D{});

  const fs::path file = dir / "levels" / "a.scene";
  CHECK(SceneSerializer::Save(s, reg, file));
  CHECK(SceneSerializer::Save(s, reg, file)); // sobrescrever existente
  CHECK(fs::exists(file) && !fs::exists(fs::path(file) += ".tmp"));

  Scene back;
  CHECK(SceneSerializer::Load(back, reg, file).ok && back.Count() == 1);
  CHECK(!SceneSerializer::Load(back, reg, dir / "nao_existe.scene").ok);
}

static void Touch(const fs::path &p) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << "x";
}

static void TestAssetDatabase(const fs::path &dir) {
  const fs::path root = dir / "assets";
  Touch(root / "a.png");
  Touch(root / "sub" / "b.glb");
  Touch(root / "readme.txt"); // ignorado

  AssetDatabase db = AssetDatabase::Build(root);
  CHECK(db.Count() == 2);
  CHECK(fs::exists(root / "a.png.meta") &&
        !fs::exists(root / "readme.txt.meta"));
  const AssetGuid ga = db.GuidOf("a.png");
  CHECK(ga.IsValid() && db.Find(ga) && db.Find(ga)->relPath == "a.png");
  CHECK(db.GuidOf("sub/b.glb").IsValid());

  // Estável entre varreduras
  AssetDatabase db2 = AssetDatabase::Build(root);
  CHECK(db2.GuidOf("a.png") == ga);

  // Cópia de arquivo com .meta duplica o GUID: o duplicado deve ser regenerado.
  fs::copy_file(root / "a.png", root / "c.png");
  fs::copy_file(root / "a.png.meta", root / "c.png.meta");
  AssetDatabase db3 = AssetDatabase::Build(root);
  CHECK(db3.Count() == 3);
  std::set<uint64_t> unique;
  for (const auto &e : db3.Entries())
    unique.insert(e.guid.value);
  CHECK(unique.size() == 3);
  CHECK(db3.GuidOf("a.png") ==
        ga); // o original (ordem lexicográfica) mantém a identidade

  // Mover asset + .meta preserva o GUID
  fs::create_directories(root / "moved");
  fs::rename(root / "sub" / "b.glb", root / "moved" / "b.glb");
  fs::rename(root / "sub" / "b.glb.meta", root / "moved" / "b.glb.meta");
  AssetDatabase db4 = AssetDatabase::Build(root);
  CHECK(db4.GuidOf("moved/b.glb") == db3.GuidOf("sub/b.glb"));

  AssetGuid parsed;
  CHECK(AssetGuid::FromString(ga.ToString(), parsed) && parsed == ga);
  CHECK(!AssetGuid::FromString("zz", parsed) &&
        !AssetGuid::FromString("", parsed));
}

static void TestCommandQueue() {
  DeferredCommandQueue q;
  int order = 0, a = 0, b = 0;
  std::string payload = "grande?"; // std::string cabe em 64 bytes
  q.Enqueue([&] {
    a = ++order;
    q.Enqueue([&] { b = ++order; }); // vai para o PRÓXIMO flush
  });
  q.Enqueue([payload = std::move(payload), &order] {
    order += static_cast<int>(payload.size()) * 0;
  });
  q.Enqueue(DeferredCommandQueue::Command{}); // vazio é ignorado
  q.Flush();
  CHECK(a == 1 && b == 0 && !q.Empty());
  q.Flush();
  CHECK(b == 2 && q.Empty());
}

static void TestHierarchyAndWatcher(const fs::path &dir) {
  Scene s;
  Entity root = s.Create("root");
  Entity child = s.Create("child");
  Entity grand = s.Create("grand");
  s.Add<Transform3D>(root, Transform3D{{10, 0, 0}, {}, {1, 1, 1}});
  s.Add<Transform3D>(child, Transform3D{{2, 3, 0}, {}, {1, 1, 1}});
  s.Add<Transform3D>(grand, Transform3D{{0, 0, 5}, {}, {1, 1, 1}});

  CHECK(s.SetParent(child, root));
  CHECK(s.SetParent(grand, child));
  CHECK(!s.SetParent(root, grand)); // ciclo proibido
  CHECK(!s.SetParent(root, root));  // auto-pai proibido
  CHECK(s.Parent(child) == root && s.Parent(grand) == child &&
        !s.Parent(root).IsValid());
  CHECK(s.IsAncestorOf(root, grand));

  const Vector3 wp = WorldPosition(s, grand);
  CHECK(wp.x == 12.0f && wp.y == 3.0f && wp.z == 5.0f);

  // Round-trip de hierarquia em JSON
  TypeRegistry reg;
  RegisterBuiltinComponents(reg);
  const std::string j = SceneSerializer::ToJson(s, reg);
  Scene dst;
  CHECK(SceneSerializer::FromJson(dst, reg, j).ok);
  Entity r2, c2, g2;
  dst.ForEachEntity([&](Entity e) {
    if (dst.Name(e) == "root")
      r2 = e;
    else if (dst.Name(e) == "child")
      c2 = e;
    else if (dst.Name(e) == "grand")
      g2 = e;
  });
  CHECK(dst.Parent(c2) == r2 && dst.Parent(g2) == c2);

  // Destruir o pai destrói a subárvore inteira
  s.Destroy(root);
  s.FlushDestroyed();
  CHECK(s.Count() == 0 && !s.IsAlive(root) && !s.IsAlive(child) &&
        !s.IsAlive(grand));

  // AssetWatcher: detecta adição e remoção
  const fs::path wroot = dir / "watch";
  Touch(wroot / "a.glb");
  AssetSnapshot s1 = AssetWatcher::Scan(wroot);
  Touch(wroot / "b.wav");
  fs::remove(wroot / "a.glb");
  AssetSnapshot s2 = AssetWatcher::Scan(wroot);
  AssetChanges ch = AssetWatcher::Diff(s1, s2);
  CHECK(ch.added.size() == 1 && ch.added[0] == "b.wav");
  CHECK(ch.removed.size() == 1 && ch.removed[0] == "a.glb");
}

static void TestAnimationAndClothingPrefab(const fs::path &dir) {
  TypeRegistry reg;
  RegisterBuiltinComponents(reg);

  Scene s;
  Entity hero = s.Create("Hero");
  Entity jacket = s.Create("Jacket");
  Entity sword = s.Create("Sword");
  s.Add<Transform3D>(hero);
  s.Add<Animator>(
      hero, Animator{AssetGuid{0x1111ull}, "Run", 1.25f, true, true, 0.4f});
  s.Add<SkinnedMeshRenderer>(
      hero, SkinnedMeshRenderer{AssetGuid{0x2222ull}, Entity{}, WHITE, true});

  s.Add<Transform3D>(jacket);
  s.SetParent(jacket, hero);
  s.Add<SkinnedMeshRenderer>(
      jacket, SkinnedMeshRenderer{AssetGuid{0x3333ull}, hero, WHITE, true});

  s.Add<Transform3D>(sword);
  s.SetParent(sword, hero);
  s.Add<MeshRenderer>(sword, MeshRenderer{AssetGuid{0x4444ull}, WHITE, true});
  s.Add<BoneAttachment>(
      sword,
      BoneAttachment{hero, "hand_r", {0, 0.1f, 0}, {90, 0, 0}, {1, 1, 1}});

  const fs::path pf = dir / "prefabs" / "hero_equipped.prefab";
  CHECK(SceneSerializer::SavePrefab(s, reg, hero, pf));

  Scene game;
  PrefabInstantiateResult res =
      SceneSerializer::InstantiatePrefab(game, reg, pf);
  CHECK(res.ok && res.entities == 3);

  Entity gJacket, gSword;
  game.ForEachChild(res.root, [&](Entity c) {
    if (game.Name(c) == "Jacket")
      gJacket = c;
    else if (game.Name(c) == "Sword")
      gSword = c;
  });
  CHECK(gJacket.IsValid() && gSword.IsValid());
  CHECK(game.Get<Animator>(res.root) &&
        game.Get<Animator>(res.root)->currentClip == "Run");
  CHECK(game.Get<SkinnedMeshRenderer>(gJacket) &&
        game.Get<SkinnedMeshRenderer>(gJacket)->skeletonSource == res.root);
  CHECK(game.Get<BoneAttachment>(gSword) &&
        game.Get<BoneAttachment>(gSword)->targetEntity == res.root &&
        game.Get<BoneAttachment>(gSword)->boneName == "hand_r");
}

static void TestUpdateSkinnedModelNormals() {
  Mesh mesh{};
  mesh.vertexCount = 1;
  mesh.triangleCount = 0;
  mesh.boneCount = 1;

  float verts[3] = {1.0f, 0.0f, 0.0f};
  float norms[3] = {1.0f, 0.0f, 0.0f};
  float animVerts[3] = {0.0f, 0.0f, 0.0f};
  float animNorms[3] = {0.0f, 0.0f, 0.0f};
  unsigned char boneIds[4] = {0, 0, 0, 0};
  float boneWeights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
  Matrix boneMatrices[1] = {MatrixIdentity()};

  mesh.vertices = verts;
  mesh.normals = norms;
  mesh.animVertices = animVerts;
  mesh.animNormals = animNorms;
  mesh.boneIds = boneIds;
  mesh.boneWeights = boneWeights;
  mesh.boneMatrices = boneMatrices;
  mesh.vboId = nullptr; // headless: sem OpenGL

  BoneInfo bone{};
  bone.parent = -1;
  Transform bindPose[1] = {
      Transform{{0.0f, 0.0f, 0.0f}, QuaternionIdentity(), {1.0f, 1.0f, 1.0f}}};

  Model model{};
  model.meshCount = 1;
  model.meshes = &mesh;
  model.boneCount = 1;
  model.bones = &bone;
  model.bindPose = bindPose;

  // Frame com rotação de 90° em Y e translação grande (+10, -5, +3)
  Transform framePose[1] = {
      Transform{{10.0f, -5.0f, 3.0f},
                QuaternionFromAxisAngle(Vector3{0.0f, 1.0f, 0.0f},
                                        90.0f * DEG2RAD),
                {1.0f, 1.0f, 1.0f}}};
  Transform *framePtrs[1] = {framePose};

  ModelAnimation anim{};
  anim.boneCount = 1;
  anim.frameCount = 1;
  anim.bones = &bone;
  anim.framePoses = framePtrs;

  RenderingServer::UpdateSkinnedModel(model, anim, 0);

  // Posição deve ter rotação (1,0,0 -> 0,0,-1) + translação (10,-5,3) =
  // (10,-5,2)
  CHECK(std::fabs(animVerts[0] - 10.0f) < 1e-4f);
  CHECK(std::fabs(animVerts[1] - (-5.0f)) < 1e-4f);
  CHECK(std::fabs(animVerts[2] - 2.0f) < 1e-4f);

  // Normal deve ter SOMENTE rotação (0,0,-1) e comprimento unitário (ZERO
  // vazamento da translação!)
  const float nLen = std::sqrt(animNorms[0] * animNorms[0] +
                               animNorms[1] * animNorms[1] +
                               animNorms[2] * animNorms[2]);
  CHECK(std::fabs(nLen - 1.0f) < 1e-4f);
  CHECK(std::fabs(animNorms[0] - 0.0f) < 1e-4f);
  CHECK(std::fabs(animNorms[1] - 0.0f) < 1e-4f);
  CHECK(std::fabs(animNorms[2] - (-1.0f)) < 1e-4f);
}

static void TestComputeOcclusionMaskIndices() {
  // Base body: 2 triângulos separados:
  // Tri 0 em z = 0.015 (atravessando 1.5 cm para fora da roupa em z = 0.0)
  // Tri 1 em y = 0.50 (exposto — ex: rosto/pescoço bem fora da roupa)
  float baseVerts[18] = {
      // Tri 0 (coberto/atravessando)
      0.0f, 0.0f, 0.015f, 0.04f, 0.0f, 0.015f, 0.02f, 0.04f, 0.015f,
      // Tri 1 (exposto)
      0.0f, 0.50f, 0.0f, 0.04f, 0.50f, 0.0f, 0.02f, 0.54f, 0.0f};
  float baseNorms[18] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
  unsigned short baseIdx[6] = {0, 1, 2, 3, 4, 5};

  Mesh baseMesh{};
  baseMesh.vertexCount = 6;
  baseMesh.triangleCount = 2;
  baseMesh.vertices = baseVerts;
  baseMesh.normals = baseNorms;
  baseMesh.indices = baseIdx;

  Model baseModel{};
  baseModel.meshCount = 1;
  baseModel.meshes = &baseMesh;

  // Roupa cobrindo x=[-0.05, 0.10], y=[-0.05, 0.10], z=0.0
  float clothVerts[12] = {-0.05f, -0.05f, 0.0f, 0.10f,  -0.05f, 0.0f,
                          0.10f,  0.10f,  0.0f, -0.05f, 0.10f,  0.0f};
  float clothNorms[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
  unsigned short clothIdx[6] = {0, 1, 2, 0, 2, 3};

  Mesh clothMesh{};
  clothMesh.vertexCount = 4;
  clothMesh.triangleCount = 2;
  clothMesh.vertices = clothVerts;
  clothMesh.normals = clothNorms;
  clothMesh.indices = clothIdx;

  Model clothModel{};
  clothModel.meshCount = 1;
  clothModel.meshes = &clothMesh;

  OccluderInput occ{&clothModel, 0u};
  std::vector<std::vector<unsigned short>> outIdx;
  std::vector<bool> outMasked;
  RenderingServer::ComputeOcclusionMaskIndices(
      baseModel, &occ, 1, OcclusionMaskParams{}, outIdx, outMasked);

  CHECK(outMasked.size() == 1 && outMasked[0]);
  // Tri 0 oculto, Tri 1 preservado (3 índices restantes: 3, 4, 5)
  CHECK(outIdx[0].size() == 3 && outIdx[0][0] == 3 && outIdx[0][1] == 4 &&
        outIdx[0][2] == 5);

  // Se o submesh da roupa estiver oculto via hiddenMeshMask, nada é mascarado
  occ.hiddenMeshMask = 1u;
  RenderingServer::ComputeOcclusionMaskIndices(
      baseModel, &occ, 1, OcclusionMaskParams{}, outIdx, outMasked);
  CHECK(outMasked.size() == 1 && !outMasked[0]);
}

static void TestPhysicsRigidBodyAndTriggers(const fs::path &dir) {
  PhysicsServer physics;
  physics.Init();
  CHECK(physics.IsInitialized());

  // Persistência de CollisionLayersConfig
  physics.Layers().names[7] = "EnemyHurtbox";
  const fs::path layersPath = dir / "physics_layers.json";
  CHECK(physics.Layers().Save(layersPath));
  CollisionLayersConfig loadedLayers;
  CHECK(loadedLayers.Load(layersPath));
  CHECK(loadedLayers.NameOf(7) == "EnemyHurtbox");

  Scene s;
  EventBus bus;

  int collisionEnters = 0;
  int triggerEnters = 0;
  Entity lastTriggerA{}, lastTriggerB{};
  bus.Subscribe<CollisionEnterEvent>(
      [&](const CollisionEnterEvent &) { ++collisionEnters; });
  bus.Subscribe<TriggerEnterEvent>([&](const TriggerEnterEvent &ev) {
    ++triggerEnters;
    lastTriggerA = ev.triggerEntity;
    lastTriggerB = ev.otherEntity;
  });

  // Chão estático em y = -0.5 (topo em y = 0.0)
  Entity floor = s.Create("Floor");
  s.Add<Transform3D>(floor, Transform3D{{0.0f, -0.5f, 0.0f}, {}, {1, 1, 1}});
  Collider floorCol;
  floorCol.shape = static_cast<int>(ColliderShape::Box);
  floorCol.size = {20.0f, 1.0f, 20.0f};
  floorCol.layer = 1; // World
  floorCol.mask = -1;
  s.Add<Collider>(floor, floorCol);

  // Caixa dinâmica caindo de y = 2.0
  Entity box = s.Create("Box");
  s.Add<Transform3D>(box, Transform3D{{0.0f, 2.0f, 0.0f}, {}, {1, 1, 1}});
  RigidBody rb;
  rb.bodyType = static_cast<int>(BodyType::Dynamic);
  rb.mass = 2.0f;
  s.Add<RigidBody>(box, rb);
  Collider boxCol;
  boxCol.shape = static_cast<int>(ColliderShape::Box);
  boxCol.size = {1.0f, 1.0f, 1.0f};
  boxCol.layer = 0;
  boxCol.mask = -1;
  s.Add<Collider>(box, boxCol);

  // Hitbox (layer 3 -> só detecta layer 4) e Hurtbox (layer 4 -> só detecta
  // layer 3)
  Entity hitbox = s.Create("SwordHitbox");
  s.Add<Transform3D>(hitbox, Transform3D{{5.0f, 1.0f, 0.0f}, {}, {1, 1, 1}});
  Collider hitCol;
  hitCol.shape = static_cast<int>(ColliderShape::Sphere);
  hitCol.radius = 0.5f;
  hitCol.isTrigger = true;
  hitCol.role = static_cast<int>(ColliderRole::Hitbox);
  hitCol.layer = 3;
  hitCol.mask = static_cast<int>(CollisionLayerBit(4));
  s.Add<Collider>(hitbox, hitCol);

  Entity hurtbox = s.Create("EnemyHurtbox");
  s.Add<Transform3D>(hurtbox, Transform3D{{7.0f, 1.0f, 0.0f}, {}, {1, 1, 1}});
  Collider hurtCol;
  hurtCol.shape = static_cast<int>(ColliderShape::Capsule);
  hurtCol.radius = 0.4f;
  hurtCol.height = 1.6f;
  hurtCol.isTrigger = true;
  hurtCol.role = static_cast<int>(ColliderRole::Hurtbox);
  hurtCol.layer = 4;
  hurtCol.mask = static_cast<int>(CollisionLayerBit(3));
  s.Add<Collider>(hurtbox, hurtCol);

  // 90 passos a 60Hz (1.5s): caixa cai no chão; hitbox ainda está distante
  for (int i = 0; i < 90; ++i) {
    physics.SyncAndStep(s, 1.0f / 60.0f, bus);
  }

  const float boxY = s.Get<Transform3D>(box)->position.y;
  CHECK(boxY < 0.7f && boxY > 0.35f); // repousou sobre o chão (centro ~0.5)
  CHECK(collisionEnters > 0);
  CHECK(triggerEnters == 0);

  // Move hitbox para dentro do hurtbox
  s.Get<Transform3D>(hitbox)->position = {7.0f, 1.0f, 0.0f};
  for (int i = 0; i < 4; ++i) {
    physics.SyncAndStep(s, 1.0f / 60.0f, bus);
  }
  CHECK(triggerEnters > 0);
  CHECK((lastTriggerA == hitbox && lastTriggerB == hurtbox) ||
        (lastTriggerA == hurtbox && lastTriggerB == hitbox));

  // Raycast no chão filtrado pela camada World (layer 1)
  RaycastHit hit{};
  CHECK(physics.Raycast({0.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, hit,
                        CollisionLayerBit(1)));
  CHECK(hit.entity == floor && std::fabs(hit.point.y) < 0.05f);

  // CharacterController: gravidade, grounded e subida de degrau (0.25m)
  Entity player = s.Create("Player");
  s.Add<Transform3D>(player, Transform3D{{-4.0f, 0.5f, 0.0f}, {}, {1, 1, 1}});
  CharacterController cc;
  cc.radius = 0.35f;
  cc.height = 1.75f;
  cc.stepHeight = 0.35f;
  cc.maxSlopeDeg = 45.0f;
  cc.gravity = -19.62f;
  s.Add<CharacterController>(player, cc);

  // Degrau de 0.25m em x = -2.5 (topo em y = 0.25)
  Entity step = s.Create("Step");
  s.Add<Transform3D>(step, Transform3D{{-2.0f, 0.125f, 0.0f}, {}, {1, 1, 1}});
  Collider stepCol;
  stepCol.shape = static_cast<int>(ColliderShape::Box);
  stepCol.size = {2.0f, 0.25f, 4.0f};
  stepCol.layer = 1;
  stepCol.mask = -1;
  s.Add<Collider>(step, stepCol);

  // Deixa pousar no chão
  for (int i = 0; i < 45; ++i) {
    physics.SyncAndStep(s, 1.0f / 60.0f, bus);
  }
  CHECK(s.Get<CharacterController>(player)->grounded);
  CHECK(std::fabs(s.Get<Transform3D>(player)->position.y) < 0.08f);

  // Anda em +X sobre o degrau de 0.25m
  s.Get<CharacterController>(player)->desiredVelocity = {3.0f, 0.0f, 0.0f};
  for (int i = 0; i < 60; ++i) {
    physics.SyncAndStep(s, 1.0f / 60.0f, bus);
  }
  CHECK(s.Get<CharacterController>(player)->grounded);
  CHECK(s.Get<Transform3D>(player)->position.y > 0.20f);

  // Serialização dos novos componentes físicos
  TypeRegistry reg;
  RegisterBuiltinComponents(reg);
  const std::string json = SceneSerializer::ToJson(s, reg);
  Scene restored;
  SceneLoadResult lr = SceneSerializer::FromJson(restored, reg, json);
  CHECK(lr.ok && lr.warnings.empty());

  physics.Shutdown();
}

static void TestParentMeshColliderFromChildren() {
  PhysicsServer physics;
  physics.Init();

  // Malha sintética 2x2m em y = 0 (x in [-1,1], z in [-1,1])
  float tileVerts[12] = {-1.0f, 0.0f, -1.0f, 1.0f,  0.0f, -1.0f,
                         1.0f,  0.0f, 1.0f,  -1.0f, 0.0f, 1.0f};
  unsigned short tileIdx[6] = {0, 2, 1, 0, 3, 2};
  Mesh tileMesh{};
  tileMesh.vertexCount = 4;
  tileMesh.triangleCount = 2;
  tileMesh.vertices = tileVerts;
  tileMesh.indices = tileIdx;
  Model tileModel{};
  tileModel.meshCount = 1;
  tileModel.meshes = &tileMesh;

  const AssetGuid tileGuid{0x7777ull};
  auto meshResolver = [&](AssetGuid g) -> const Model * {
    return (g == tileGuid) ? &tileModel : nullptr;
  };

  Scene s;
  EventBus bus;

  // Entidade pai SEM MeshRenderer, apenas Collider(shape = Mesh)
  Entity floorGroup = s.Create("Chao");
  s.Add<Transform3D>(floorGroup);
  Collider groupCol;
  groupCol.shape = static_cast<int>(ColliderShape::Mesh);
  groupCol.layer = 1;
  groupCol.mask = -1;
  s.Add<Collider>(floorGroup, groupCol);

  // Dois filhos ladrilhos colados: x = 0 e x = 2
  Entity tileA = s.Create("TileA");
  s.SetParent(tileA, floorGroup);
  s.Add<Transform3D>(tileA, Transform3D{{0.0f, 0.0f, 0.0f}, {}, {1, 1, 1}});
  s.Add<MeshRenderer>(tileA, MeshRenderer{tileGuid, WHITE, true});

  Entity tileB = s.Create("TileB");
  s.SetParent(tileB, floorGroup);
  s.Add<Transform3D>(tileB, Transform3D{{2.0f, 0.0f, 0.0f}, {}, {1, 1, 1}});
  s.Add<MeshRenderer>(tileB, MeshRenderer{tileGuid, WHITE, true});

  // Caixa caindo sobre o segundo ladrilho (x = 2.0)
  Entity box = s.Create("Box");
  s.Add<Transform3D>(box, Transform3D{{2.0f, 1.8f, 0.0f}, {}, {1, 1, 1}});
  RigidBody rb;
  rb.bodyType = static_cast<int>(BodyType::Dynamic);
  s.Add<RigidBody>(box, rb);
  Collider boxCol;
  boxCol.shape = static_cast<int>(ColliderShape::Box);
  boxCol.size = {0.8f, 0.8f, 0.8f};
  s.Add<Collider>(box, boxCol);

  for (int i = 0; i < 90; ++i) {
    physics.SyncAndStep(s, 1.0f / 60.0f, bus, nullptr, meshResolver);
  }

  // Caixa deve repousar em y ≈ 0.4 sobre o TileB (sem cair no vazio)
  const float boxY = s.Get<Transform3D>(box)->position.y;
  CHECK(boxY > 0.30f && boxY < 0.55f);

  // Raycast em x=0 e x=2 deve acertar o floorGroup (pai)
  RaycastHit hitA{}, hitB{};
  CHECK(physics.Raycast({0.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 6.0f, hitA,
                        CollisionLayerBit(1)));
  CHECK(hitA.entity == floorGroup && std::fabs(hitA.point.y) < 0.05f);
  CHECK(physics.Raycast({2.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 6.0f, hitB,
                        CollisionLayerBit(1)));
  CHECK(hitB.entity == floorGroup && std::fabs(hitB.point.y) < 0.05f);

  physics.Shutdown();
}

static void TestPhase4ComponentsAudioBehaviorsHud() {
  // 1. Atenuação espacial de áudio
  const float gNear = AudioServer::ComputeSpatialGain(
      {0, 0, 0}, {1, 0, 0}, 2.0f, 12.0f, 1.0f);
  const float gMid = AudioServer::ComputeSpatialGain(
      {0, 0, 0}, {7, 0, 0}, 2.0f, 12.0f, 1.0f);
  const float gFar = AudioServer::ComputeSpatialGain(
      {0, 0, 0}, {15, 0, 0}, 2.0f, 12.0f, 1.0f);
  CHECK(std::fabs(gNear - 1.0f) < 1e-4f);
  CHECK(gMid > 0.1f && gMid < 0.4f);
  CHECK(std::fabs(gFar - 0.0f) < 1e-4f);

  // 2. BehaviorRegistry + BehaviorRunner (C++ nativo zero-overhead)
  struct MoverBehavior final : IBehavior {
    int starts = 0;
    void OnStart(Scene &, Entity, EngineContext *) override { ++starts; }
    void OnFixedUpdate(Scene &s, Entity e, EngineContext *, float dt) override {
      if (Transform3D *t = s.Get<Transform3D>(e))
        t->position.x += 2.0f * dt;
    }
  };

  BehaviorRegistry breg;
  breg.Register<MoverBehavior>("Mover");
  CHECK(breg.Has("Mover"));

  Scene s;
  Entity actor = s.Create("Actor");
  s.Add<Transform3D>(actor, Transform3D{{0, 0, 0}, {}, {1, 1, 1}});
  s.Add<BehaviorComponent>(actor, BehaviorComponent{"Mover", true});

  BehaviorRunner runner;
  runner.Sync(s, breg);
  CHECK(runner.ActiveCount() == 1);
  runner.FixedUpdate(s, nullptr, 0.5f);
  CHECK(std::fabs(s.Get<Transform3D>(actor)->position.x - 1.0f) < 1e-4f);

  // Desabilitar o BehaviorComponent chama OnDestroy e remove da lista ativa
  s.Get<BehaviorComponent>(actor)->enabled = false;
  runner.Sync(s, breg);
  CHECK(runner.ActiveCount() == 0);

  // 3. UICanvas hierarquia + serialização completa de todos componentes Etapa 4
  Entity cam = s.Create("MainCam");
  s.Add<Transform3D>(cam, Transform3D{{0, 3, -6}, {15, 0, 0}, {1, 1, 1}});
  s.Add<CameraComponent>(cam, CameraComponent{65.0f, true, 0.1f, 250.0f});
  s.Add<AudioListener>(cam, AudioListener{true, 1.0f});

  Entity torch = s.Create("Torch");
  s.Add<Transform3D>(torch, Transform3D{{2, 2, 0}, {}, {1, 1, 1}});
  s.Add<LightComponent>(
      torch, LightComponent{static_cast<int>(LightType::Point),
                            ::Color{255, 190, 110, 255}, 1.5f, 10.0f, true});
  s.Add<AudioSource>(torch, AudioSource{AssetGuid{0x5555ull}, true, true, 0.8f,
                                        1.0f, true, 1.5f, 18.0f});

  Entity canvas = s.Create("HUD");
  s.Add<UICanvas>(canvas, UICanvas{true, 1});
  Entity bar = s.Create("HPBar");
  s.SetParent(bar, canvas);
  s.Add<UIPanel>(bar);
  s.Add<UIText>(bar, UIText{"HP", 32.0f, 28.0f, 18, WHITE, true});
  s.Add<UIBar>(bar);
  CHECK(HudRenderer::IsEntityCanvasEnabled(s, bar));
  s.Get<UICanvas>(canvas)->enabled = false;
  CHECK(!HudRenderer::IsEntityCanvasEnabled(s, bar));
  s.Get<UICanvas>(canvas)->enabled = true;

  TypeRegistry reg;
  RegisterBuiltinComponents(reg);
  const std::string json = SceneSerializer::ToJson(s, reg);
  Scene restored;
  SceneLoadResult lr = SceneSerializer::FromJson(restored, reg, json);
  CHECK(lr.ok && lr.warnings.empty());
  CHECK(SceneSerializer::ToJson(restored, reg) == json);
}

static void TestPhase5ProjectConfigAndSchema(const fs::path &dir) {
  ProjectConfig cfg;
  cfg.name = "DungeonDemo";
  cfg.initialScene = "scenes/level1.scene";
  cfg.windowWidth = 1600;
  cfg.windowHeight = 900;
  cfg.inputBindings["dodge"] = "LEFT_SHIFT";

  const fs::path p = dir / "project.json";
  CHECK(cfg.Save(p));

  ProjectConfig loaded;
  CHECK(loaded.Load(p));
  CHECK(loaded.name == "DungeonDemo");
  CHECK(loaded.initialScene == "scenes/level1.scene");
  CHECK(loaded.windowWidth == 1600 && loaded.windowHeight == 900);
  CHECK(loaded.inputBindings["dodge"] == "LEFT_SHIFT");

  TypeRegistry reg;
  RegisterBuiltinComponents(reg);
  const std::string schemaStr = SceneSchemaGenerator::GenerateSceneSchema(reg);
  CHECK(!schemaStr.empty());
  CHECK(schemaStr.find("\"$schema\"") != std::string::npos);
  CHECK(schemaStr.find("\"SkinnedMeshRenderer\"") != std::string::npos);
  CHECK(schemaStr.find("\"CharacterController\"") != std::string::npos);
  CHECK(schemaStr.find("\"CameraComponent\"") != std::string::npos);
  CHECK(schemaStr.find("\"LightComponent\"") != std::string::npos);
  CHECK(schemaStr.find("\"UIBar\"") != std::string::npos);
}

static void TestSprint1EngineExtensions() {
  // 1. HudRenderer::ResolveAnchoredRect
  const Rectangle rBR =
      HudRenderer::ResolveAnchoredRect(UIAnchor::BottomRight, -20, -20, 200, 60,
                                       1280, 720);
  CHECK(std::fabs(rBR.x - 1060.0f) < 1e-3f &&
        std::fabs(rBR.y - 640.0f) < 1e-3f);

  // 2. OverlapSphere / OverlapBox + VehicleComponent
  PhysicsServer physics;
  physics.Init();
  Scene s;
  EventBus bus;

  Entity floor = s.Create("Floor");
  s.Add<Transform3D>(floor, Transform3D{{0.0f, -0.5f, 0.0f}, {}, {1, 1, 1}});
  Collider fc;
  fc.shape = static_cast<int>(ColliderShape::Box);
  fc.size = {100.0f, 1.0f, 100.0f};
  fc.layer = 1;
  fc.mask = -1;
  s.Add<Collider>(floor, fc);

  Entity target = s.Create("MagicBarrier");
  s.Add<Transform3D>(target, Transform3D{{0.0f, 1.0f, 3.0f}, {}, {1, 1, 1}});
  Collider tc;
  tc.shape = static_cast<int>(ColliderShape::Box);
  tc.size = {2.0f, 2.0f, 0.5f};
  tc.layer = 3;
  tc.mask = -1;
  s.Add<Collider>(target, tc);

  Entity car = s.Create("RunicCar");
  s.Add<Transform3D>(car, Transform3D{{10.0f, 0.2f, 0.0f}, {}, {1, 1, 1}});
  VehicleComponent vc;
  vc.throttleInput = 1.0f;
  s.Add<VehicleComponent>(car, vc);

  for (int i = 0; i < 30; ++i) {
    physics.SyncAndStep(s, 1.0f / 60.0f, bus);
  }

  Entity hits[8]{};
  const size_t nSph = physics.OverlapSphere(
      {0.0f, 1.0f, 2.5f}, 1.2f, hits, 8, CollisionLayerBit(3));
  CHECK(nSph == 1 && hits[0] == target);

  const size_t nBox = physics.OverlapBox(
      {0.0f, 1.0f, 2.6f}, {1.0f, 1.0f, 1.0f}, QuaternionIdentity(), hits, 8,
      CollisionLayerBit(3));
  CHECK(nBox == 1 && hits[0] == target);

  // Veículo acelerou para frente (+Z) e manteve-se grounded
  CHECK(s.Get<VehicleComponent>(car)->grounded);
  CHECK(s.Get<Transform3D>(car)->position.z > 1.0f);

  physics.Shutdown();
}

static void TestUdpNetTransportLoopback() {
  UdpTransport host;
  CHECK(host.StartHost(0)); // porta efêmera livre
  const uint16_t port = host.LocalPort();
  CHECK(port > 0);

  UdpTransport client;
  CHECK(client.ConnectClient("127.0.0.1", port));

  const char msg[] = "ARCANE_PING";
  CHECK(client.SendToPeer(0, msg, sizeof(msg)));

  char buf[64]{};
  uint32_t peerId = 0;
  size_t n = 0;
  for (int i = 0; i < 50 && n == 0; ++i) {
    n = host.PollPacket(peerId, buf, sizeof(buf));
  }
  CHECK(n == sizeof(msg) && peerId == 1 && host.PeerCount() == 1);
  CHECK(std::string(buf) == "ARCANE_PING");

  const char reply[] = "ARCANE_PONG";
  CHECK(host.SendToPeer(peerId, reply, sizeof(reply)));
  n = 0;
  for (int i = 0; i < 50 && n == 0; ++i) {
    n = client.PollPacket(peerId, buf, sizeof(buf));
  }
  CHECK(n == sizeof(reply) && std::string(buf) == "ARCANE_PONG");

  client.Stop();
  host.Stop();
}

int main() {
  const fs::path dir = fs::temp_directory_path() / "arcane_phase2_tests";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);

  TestSceneLifecycle();
  TestSerializer();
  TestAtomicIO(dir);
  TestAssetDatabase(dir);
  TestCommandQueue();
  TestHierarchyAndWatcher(dir);
  TestAnimationAndClothingPrefab(dir);
  TestUpdateSkinnedModelNormals();
  TestComputeOcclusionMaskIndices();
  TestPhysicsRigidBodyAndTriggers(dir);
  TestParentMeshColliderFromChildren();
  TestPhase4ComponentsAudioBehaviorsHud();
  TestPhase5ProjectConfigAndSchema(dir);
  TestSprint1EngineExtensions();
  TestUdpNetTransportLoopback();

  fs::remove_all(dir, ec);
  std::printf(g_failures == 0 ? "OK: todos os testes passaram\n"
                              : "%d falha(s)\n",
              g_failures);
  return g_failures == 0 ? 0 : 1;
}
