#include "engine/assets/asset_database.h"
#include "engine/assets/asset_watcher.h"
#include "engine/core/command_queue.h"
#include "engine/platform/file_io.h"
#include "engine/scene/components.h"
#include "engine/scene/scene_serializer.h"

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

  fs::remove_all(dir, ec);
  std::printf(g_failures == 0 ? "OK: todos os testes passaram\n"
                              : "%d falha(s)\n",
              g_failures);
  return g_failures == 0 ? 0 : 1;
}
