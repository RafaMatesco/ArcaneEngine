#include "editor_app.h"

#include "engine/platform/crash_log.h"
#include "engine/platform/file_dialog.h"
#include "engine/platform/file_io.h"
#include "engine/servers/rendering_server.h"

#include <nlohmann/json.hpp>

#include "imgui.h"
#include "raymath.h"
#include "rlImGui.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>

namespace fs = std::filesystem;

namespace editor {

using engine::Animator;
using engine::AssetGuid;
using engine::BoneAttachment;
using engine::Entity;
using engine::MeshRenderer;
using engine::SkinnedMeshRenderer;
using engine::Transform3D;

namespace {

constexpr Color kSky{38, 40, 48, 255};
constexpr double kWatchIntervalSec = 1.5;

fs::path WithSuffix(fs::path p, const char *suffix) {
  p += suffix;
  return p;
}

std::string LowerExt(const std::string &relPath) {
  std::string e = fs::path(relPath).extension().string();
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return e;
}

// Extrai posição, eixo/ângulo e escala de uma matriz mundo afim (sem
// cisalhamento).
void DecomposeWorldMatrix(const Matrix &m, Vector3 &outPos, Vector3 &outAxis,
                          float &outAngleDeg, Vector3 &outScale) {
  outPos = Vector3{m.m12, m.m13, m.m14};
  Vector3 colX{m.m0, m.m1, m.m2};
  Vector3 colY{m.m4, m.m5, m.m6};
  Vector3 colZ{m.m8, m.m9, m.m10};
  outScale =
      Vector3{Vector3Length(colX), Vector3Length(colY), Vector3Length(colZ)};

  Matrix rot = MatrixIdentity();
  if (outScale.x > 1e-6f) {
    rot.m0 = colX.x / outScale.x;
    rot.m1 = colX.y / outScale.x;
    rot.m2 = colX.z / outScale.x;
  }
  if (outScale.y > 1e-6f) {
    rot.m4 = colY.x / outScale.y;
    rot.m5 = colY.y / outScale.y;
    rot.m6 = colY.z / outScale.y;
  }
  if (outScale.z > 1e-6f) {
    rot.m8 = colZ.x / outScale.z;
    rot.m9 = colZ.y / outScale.z;
    rot.m10 = colZ.z / outScale.z;
  }

  const Quaternion q = QuaternionFromMatrix(rot);
  float angleRad = 0.0f;
  QuaternionToAxisAngle(q, &outAxis, &angleRad);
  if (angleRad < 1e-4f || Vector3LengthSqr(outAxis) < 1e-8f) {
    outAxis = Vector3{0.0f, 1.0f, 0.0f};
    outAngleDeg = 0.0f;
  } else {
    outAngleDeg = angleRad * RAD2DEG;
  }
}

void DrawOrientedBoxWires(engine::DebugDraw &dd, const BoundingBox &localBounds,
                          const Matrix &world, Color col) {
  const Vector3 mn = localBounds.min;
  const Vector3 mx = localBounds.max;
  const Vector3 c[8] = {
      Vector3Transform({mn.x, mn.y, mn.z}, world),
      Vector3Transform({mx.x, mn.y, mn.z}, world),
      Vector3Transform({mx.x, mx.y, mn.z}, world),
      Vector3Transform({mn.x, mx.y, mn.z}, world),
      Vector3Transform({mn.x, mn.y, mx.z}, world),
      Vector3Transform({mx.x, mn.y, mx.z}, world),
      Vector3Transform({mx.x, mx.y, mx.z}, world),
      Vector3Transform({mn.x, mx.y, mx.z}, world),
  };
  constexpr int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                                {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
  for (const auto &e : edges)
    dd.Line(c[e[0]], c[e[1]], col);
}

} // namespace

EditorApp::EditorApp(fs::path projectDir) : projectDir_(std::move(projectDir)) {
  assetsRoot_ = projectDir_ / "assets";
  iniPath_ = (projectDir_ / ".arcane" / "editor_layout.ini").string();
}

void EditorApp::SetStatus(std::string msg) {
  statusMsg_ = std::move(msg);
  statusUntil_ = GetTime() + 4.0;
}

// ------------------------------------------------------------------ ciclo de
// vida

bool EditorApp::OnInit(engine::EngineContext &ctx) {
  ctx_ = &ctx;
  std::error_code ec;
  fs::create_directories(projectDir_ / ".arcane", ec);
  fs::create_directories(assetsRoot_, ec);

  engine::RegisterBuiltinComponents(types_);
  ctx.physics.Layers().Load(projectDir_ / ".arcane" / "physics_layers.json");

  rlImGuiSetup(true);
  ImGuiIO &io = ImGui::GetIO();
  io.ConfigFlags |=
      ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
  io.IniFilename = iniPath_.c_str();

  camera_.up = Vector3{0.0f, 1.0f, 0.0f};
  camera_.fovy = 60.0f;
  camera_.projection = CAMERA_PERSPECTIVE;

  StartAssetScan();
  NewScene();
  lastAutosave_ = GetTime();
  lastWatchScan_ = GetTime();

  const fs::path untitled = projectDir_ / ".arcane" / "untitled.autosave";
  if (fs::exists(untitled, ec)) {
    recoveryPath_ = untitled;
    recoveryTarget_.clear();
    openRecovery_ = true;
  } else {
    openStartupModal_ = true;
  }
  return true;
}

void EditorApp::FixedUpdate(engine::EngineContext &ctx, float fixedDt) {
  if (mode_ == EditorMode::Playing) {
    behaviors_.Sync(scene_, behaviorRegistry_, &ctx);
    behaviors_.FixedUpdate(scene_, &ctx, fixedDt);
    ctx.physics.SyncAndStep(
        scene_, fixedDt, ctx.events,
        [this](Entity e) { return ResolveEntityWorldMatrix(e); },
        [this, &ctx](AssetGuid guid) -> const Model * {
          const ModelInfo *mi = GetModelInfo(guid);
          return (mi && mi->valid) ? ctx.assets.GetModel(mi->handle) : nullptr;
        });
    ++playFixedTicks_;
    viewportDirty_ = true;
  }
}

void EditorApp::Update(engine::EngineContext &ctx, float dt) {
  PollAssetScan();
  PollAssetImport();
  if (mode_ == EditorMode::Editing) {
    PollDroppedFiles();
    PollAssetWatcher();
    AutosaveIfNeeded(false);
  } else if (!ctx.time.paused) {
    behaviors_.Sync(scene_, behaviorRegistry_, &ctx);
    behaviors_.Update(scene_, &ctx, dt);
    ctx.audio.SyncSceneAudio(
        scene_,
        [this](Entity e) {
          const Matrix w = ResolveEntityWorldMatrix(e);
          return Vector3{w.m12, w.m13, w.m14};
        },
        [this](AssetGuid guid) -> std::string {
          const auto *entry = db_.Find(guid);
          return entry ? (assetsRoot_ / entry->relPath).string()
                       : std::string();
        },
        camera_.position);
    viewportDirty_ = true;
  }
  if (modelsDirty_)
    EnsureModelsLoaded();
  if ((mode_ == EditorMode::Playing && !ctx.time.paused) ||
      (mode_ == EditorMode::Editing && animPreviewEnabled_)) {
    UpdateAnimators(dt);
  }
  if (preview_.audioLoaded && preview_.audioPlaying) {
    UpdateMusicStream(preview_.audioStream);
  }
  UpdateCamera(ctx, dt);
  UpdateWindowTitle();
}

void EditorApp::Render(engine::EngineContext &ctx, float) {
  ClearBackground(Color{25, 25, 28, 255});
  // Modo dirty em edição; contínuo durante Play (se não pausado).
  if (viewportDirty_ && viewportRt_.id != 0) {
    RenderViewportTexture(ctx);
    viewportDirty_ = false;
  }
}

void EditorApp::RenderOverlay(engine::EngineContext &ctx) {
  // Repassa caracteres coletados por InputManager::PollHardware() (que drenou
  // GetCharPressed() no início do frame) para a fila de entrada do ImGui antes
  // de ImGui::NewFrame(). O próprio ImGui ignora caracteres quando nenhum campo
  // de texto está focado.
  if (!vpLooking_) {
    ImGuiIO &io = ImGui::GetIO();
    for (uint32_t cp : ctx.input.GetTypedCodepoints()) {
      io.AddInputCharacter(cp);
    }
  }

  rlImGuiBegin();
  DrawMenuBar(ctx);
  DrawDockspace();
  DrawShortcuts();
  DrawViewportPanel(ctx);
  DrawHierarchy();
  DrawInspector();
  DrawAssetBrowser(ctx);
  DrawAssetPreview();
  DrawProfiler(ctx);
  DrawModals();

  if (mode_ == EditorMode::Editing && pendingEdit_ &&
      !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    pendingEdit_ = false;
    CommitEdit();
  }
  rlImGuiEnd();
}

void EditorApp::OnShutdown(engine::EngineContext &) {
  if (mode_ == EditorMode::Playing)
    StopPlay();
  if (pendingEdit_)
    CommitEdit();
  AutosaveIfNeeded(true);
  StopAudioPreview();
  if (dbFuture_.valid())
    dbFuture_.wait();
  if (watchFuture_.valid())
    watchFuture_.wait();
  if (importFuture_.valid())
    importFuture_.wait();
  ReleaseAllModels();
  if (viewportRt_.id != 0) {
    UnloadRenderTexture(viewportRt_);
    viewportRt_ = RenderTexture2D{};
  }
  rlImGuiShutdown();
}

// ------------------------------------------------------------------
// Play-in-Editor

void EditorApp::StartPlay() {
  if (mode_ == EditorMode::Playing)
    return;
  if (pendingEdit_) {
    pendingEdit_ = false;
    CommitEdit();
  }
  gizmo_.Cancel();
  playSnapshot_ = CaptureState();
  dirtyBeforePlay_ = sceneDirty_;
  playFixedTicks_ = 0;
  mode_ = EditorMode::Playing;
  behaviors_.Clear(scene_);
  ctx_->audio.StopSceneAudio();
  ctx_->physics.ClearWorld();
  ctx_->time.paused = false;
  viewportDirty_ = true;
  SetStatus("Modo Play ativo (edita cópia temporária)");
}

void EditorApp::StopPlay() {
  if (mode_ != EditorMode::Playing)
    return;
  mode_ = EditorMode::Editing;
  behaviors_.Clear(scene_);
  ctx_->audio.StopSceneAudio();
  ctx_->physics.ClearWorld();
  ctx_->time.paused = false;
  gizmo_.Cancel();
  RestoreState(playSnapshot_, dirtyBeforePlay_);
  playSnapshot_ = EditorState{};
  SetStatus("Modo Play encerrado (cena restaurada)");
}

// ------------------------------------------------------------------ documento

void EditorApp::NewScene() {
  if (mode_ == EditorMode::Playing)
    StopPlay();
  AutosaveIfNeeded(true);
  scene_.Clear();
  selected_ = Entity{};
  scenePath_.clear();
  undo_.Clear();
  baseline_ = CaptureState();
  sceneDirty_ = false;
  viewportDirty_ = true;
  modelsDirty_ = true;
}

fs::path EditorApp::AutosavePath() const {
  return scenePath_.empty() ? projectDir_ / ".arcane" / "untitled.autosave"
                            : WithSuffix(scenePath_, ".autosave");
}

void EditorApp::RemoveAutosave() {
  std::error_code ec;
  fs::remove(AutosavePath(), ec);
  fs::remove(projectDir_ / ".arcane" / "untitled.autosave", ec);
}

void EditorApp::AutosaveIfNeeded(bool force) {
  if (!sceneDirty_ || mode_ == EditorMode::Playing)
    return;
  const double now = GetTime();
  if (!force) {
    if (now - lastAutosave_ < 60.0)
      return;
    if (ImGui::GetCurrentContext() && ImGui::IsAnyItemActive())
      return;
  }
  lastAutosave_ = now;
  std::string err;
  if (!engine::SceneSerializer::Save(scene_, types_, AutosavePath(), &err)) {
    engine::CrashLog::Log("editor", ("autosave falhou: " + err).c_str());
  }
}

void EditorApp::OpenScene(const fs::path &absPath, bool fromAutosave) {
  if (mode_ == EditorMode::Playing)
    StopPlay();
  AutosaveIfNeeded(true);

  fs::path source = absPath;
  if (fromAutosave) {
    source = absPath.empty() ? projectDir_ / ".arcane" / "untitled.autosave"
                             : WithSuffix(absPath, ".autosave");
  }

  engine::SceneLoadResult res =
      engine::SceneSerializer::Load(scene_, types_, source);
  if (!res.ok) {
    SetStatus("Falha ao abrir: " + res.error);
    return;
  }

  scenePath_ = absPath;
  selected_ = Entity{};
  undo_.Clear();
  baseline_ = CaptureState();
  sceneDirty_ = fromAutosave;
  viewportDirty_ = true;
  modelsDirty_ = true;
  SetStatus(res.warnings.empty()
                ? "Cena aberta"
                : "Cena aberta com " + std::to_string(res.warnings.size()) +
                      " aviso(s)");

  if (!fromAutosave && !absPath.empty()) {
    std::error_code ec;
    const fs::path as = WithSuffix(absPath, ".autosave");
    if (fs::exists(as, ec) &&
        fs::last_write_time(as, ec) > fs::last_write_time(absPath, ec)) {
      recoveryPath_ = as;
      recoveryTarget_ = absPath;
      openRecovery_ = true;
    }
  }
}

bool EditorApp::SaveScene(const fs::path &absPath) {
  if (mode_ == EditorMode::Playing) {
    SetStatus("Pare o modo Play antes de salvar");
    return false;
  }
  fs::path target = absPath;
  if (target.extension() != ".scene")
    target += ".scene";

  std::string err;
  if (!engine::SceneSerializer::Save(scene_, types_, target, &err)) {
    SetStatus("Falha ao salvar: " + err);
    return false;
  }
  RemoveAutosave();
  scenePath_ = target;
  RemoveAutosave();
  sceneDirty_ = false;
  StartAssetScan();
  SetStatus("Cena salva");
  return true;
}

void EditorApp::SaveCurrentOrAskPath() {
  if (mode_ == EditorMode::Playing) {
    SetStatus("Pare o modo Play antes de salvar");
    return;
  }
  if (pendingEdit_) {
    pendingEdit_ = false;
    CommitEdit();
  }
  if (scenePath_.empty())
    openSaveAs_ = true;
  else
    SaveScene(scenePath_);
}

void EditorApp::UpdateWindowTitle() {
  std::string title = "Arcane Editor - ";
  title += scenePath_.empty() ? "sem título" : scenePath_.filename().string();
  if (mode_ == EditorMode::Playing)
    title += " [PLAY]";
  else if (sceneDirty_)
    title += "*";
  if (title != lastTitle_) {
    lastTitle_ = title;
    SetWindowTitle(title.c_str());
  }
}

// ------------------------------------------------------------------ edição /
// undo

int EditorApp::SelectionOrdinal() const {
  if (!selected_.IsValid() || !scene_.IsAlive(selected_))
    return -1;
  int ordinal = 0;
  int found = -1;
  scene_.ForEachEntity([&](Entity e) {
    if (e == selected_)
      found = ordinal;
    ++ordinal;
  });
  return found;
}

Entity EditorApp::EntityFromOrdinal(int ordinal) const {
  if (ordinal < 0)
    return Entity{};
  int i = 0;
  Entity result;
  scene_.ForEachEntity([&](Entity e) {
    if (i++ == ordinal)
      result = e;
  });
  return result;
}

EditorState EditorApp::CaptureState() const {
  return EditorState{engine::SceneSerializer::ToJson(scene_, types_, -1),
                     SelectionOrdinal()};
}

void EditorApp::RestoreState(EditorState &state, bool markDirty) {
  const engine::SceneLoadResult res =
      engine::SceneSerializer::FromJson(scene_, types_, state.json);
  if (!res.ok) {
    engine::CrashLog::Log(
        "editor", ("restauração de estado falhou: " + res.error).c_str());
    return;
  }
  selected_ = EntityFromOrdinal(state.selection);
  baseline_ = state;
  sceneDirty_ = markDirty;
  viewportDirty_ = true;
  modelsDirty_ = true;
}

void EditorApp::CommitEdit() {
  if (mode_ == EditorMode::Playing) {
    viewportDirty_ = true;
    modelsDirty_ = true;
    return;
  }
  EditorState now = CaptureState();
  if (now.json == baseline_.json) {
    baseline_.selection = now.selection;
    return;
  }
  undo_.Push(baseline_);
  baseline_ = std::move(now);
  sceneDirty_ = true;
  viewportDirty_ = true;
  modelsDirty_ = true;
}

void EditorApp::AfterWidget(bool changed) {
  if (changed) {
    if (mode_ == EditorMode::Editing) {
      pendingEdit_ = true;
      sceneDirty_ = true;
    }
    viewportDirty_ = true;
    modelsDirty_ = true;
  }
}

void EditorApp::DoUndo() {
  if (mode_ == EditorMode::Playing)
    return;
  if (pendingEdit_) {
    pendingEdit_ = false;
    CommitEdit();
  }
  EditorState cur = baseline_;
  if (undo_.Undo(cur))
    RestoreState(cur);
}

void EditorApp::DoRedo() {
  if (mode_ == EditorMode::Playing)
    return;
  if (pendingEdit_) {
    pendingEdit_ = false;
    CommitEdit();
  }
  EditorState cur = baseline_;
  if (undo_.Redo(cur))
    RestoreState(cur);
}

Entity EditorApp::CreateEntity(const std::string &name, Entity parent) {
  Entity e = scene_.Create(name);
  scene_.Add<Transform3D>(e);
  if (parent.IsValid() && scene_.IsAlive(parent))
    scene_.SetParent(e, parent);
  selected_ = e;
  CommitEdit();
  return e;
}

void EditorApp::DeleteSelected() {
  if (!selected_.IsValid() || !scene_.IsAlive(selected_))
    return;
  gizmo_.Cancel();
  scene_.Destroy(selected_);
  scene_.FlushDestroyed();
  selected_ = Entity{};
  CommitEdit();
}

std::string EditorApp::MakeNextDuplicateName(const std::string &srcName) const {
  std::string stem = srcName;
  // Remove sufixos repetidos " (cópia)" caso existam em cenas antigas
  const std::string kCopySuffix = " (cópia)";
  while (stem.size() >= kCopySuffix.size() &&
         stem.compare(stem.size() - kCopySuffix.size(), kCopySuffix.size(),
                      kCopySuffix) == 0) {
    stem.erase(stem.size() - kCopySuffix.size());
  }
  // Remove sufixo numérico no final (ex: "Tile 2" -> "Tile", "Tile_3" -> "Tile")
  while (!stem.empty() && std::isspace(static_cast<unsigned char>(stem.back())))
    stem.pop_back();
  size_t endDigits = stem.size();
  while (endDigits > 0 &&
         std::isdigit(static_cast<unsigned char>(stem[endDigits - 1]))) {
    --endDigits;
  }
  if (endDigits < stem.size() && endDigits > 0 &&
      (stem[endDigits - 1] == ' ' || stem[endDigits - 1] == '_')) {
    stem.erase(endDigits - 1);
  }
  if (stem.empty())
    stem = "Entidade";

  auto nameExists = [&](const std::string &cand) -> bool {
    bool found = false;
    scene_.ForEachEntity([&](Entity e) {
      if (!found && scene_.Name(e) == cand)
        found = true;
    });
    return found;
  };

  for (int n = 2; n < 10000; ++n) {
    const std::string cand = stem + " " + std::to_string(n);
    if (!nameExists(cand))
      return cand;
  }
  return stem + " 2";
}

void EditorApp::DuplicateSelected() {
  if (!selected_.IsValid() || !scene_.IsAlive(selected_))
    return;
  const Entity src = selected_;
  Entity copy = scene_.Create(MakeNextDuplicateName(scene_.Name(src)));
  const Entity parent = scene_.Parent(src);
  if (parent.IsValid())
    scene_.SetParent(copy, parent);

  // Copia todos os componentes registrados via TypeRegistry (agnóstico a tipos
  // de jogo).
  for (size_t i = 0; i < types_.Count(); ++i) {
    const engine::TypeInfo &ti = types_.At(i);
    const void *srcData = ti.getConst(scene_, src);
    if (!srcData)
      continue;
    void *dstData = ti.add(scene_, copy);
    for (const engine::PropInfo &p : ti.props) {
      switch (p.type) {
      case engine::PropType::Bool:
        p.As<bool>(dstData) = p.As<bool>(srcData);
        break;
      case engine::PropType::Int:
        p.As<int>(dstData) = p.As<int>(srcData);
        break;
      case engine::PropType::Float:
        p.As<float>(dstData) = p.As<float>(srcData);
        break;
      case engine::PropType::Vec3:
        p.As<Vector3>(dstData) = p.As<Vector3>(srcData);
        break;
      case engine::PropType::Color:
        p.As<::Color>(dstData) = p.As<::Color>(srcData);
        break;
      case engine::PropType::String:
        p.As<std::string>(dstData) = p.As<std::string>(srcData);
        break;
      case engine::PropType::Asset:
        p.As<AssetGuid>(dstData) = p.As<AssetGuid>(srcData);
        break;
      case engine::PropType::EntityRef:
        p.As<Entity>(dstData) = p.As<Entity>(srcData);
        break;
      }
    }
  }
  if (Transform3D *t = scene_.Get<Transform3D>(copy)) {
    if (HasParentMeshCollider(copy)) {
      t->position.x += 0.1f;
      ApplyMagneticSnapToChild(copy, true);
    } else {
      t->position.x += 0.5f;
    }
  }
  selected_ = copy;
  CommitEdit();
}

Entity EditorApp::InstantiateModel(AssetGuid guid) {
  const auto *entry = db_.Find(guid);
  Entity e = scene_.Create(entry ? fs::path(entry->relPath).stem().string()
                                 : std::string("Modelo"));
  Transform3D t;
  const Vector3 f = CameraForward();
  t.position = Vector3Add(camPos_, Vector3Scale(f, 6.0f));
  scene_.Add<Transform3D>(e, t);
  MeshRenderer mr;
  mr.model = guid;
  scene_.Add<MeshRenderer>(e, mr);
  selected_ = e;
  CommitEdit();
  return e;
}

Entity EditorApp::InstantiatePrefabAsset(AssetGuid guid, Entity parent,
                                         bool placeInFrontOfCamera) {
  const auto *entry = db_.Find(guid);
  if (!entry) {
    SetStatus("Prefab não encontrado no AssetDatabase");
    return Entity{};
  }
  const fs::path absPath = assetsRoot_ / entry->relPath;
  engine::PrefabInstantiateResult res =
      engine::SceneSerializer::InstantiatePrefab(scene_, types_, absPath,
                                                 parent, guid);
  if (!res.ok) {
    SetStatus("Falha ao instanciar prefab: " + res.error);
    return Entity{};
  }

  if (placeInFrontOfCamera && !parent.IsValid()) {
    if (Transform3D *t = scene_.Get<Transform3D>(res.root)) {
      t->position = Vector3Add(camPos_, Vector3Scale(CameraForward(), 6.0f));
    }
  }
  selected_ = res.root;
  CommitEdit();
  SetStatus(res.warnings.empty()
                ? "Prefab instanciado (" + std::to_string(res.entities) +
                      " entidade(s))"
                : "Prefab instanciado com " +
                      std::to_string(res.warnings.size()) + " aviso(s)");
  return res.root;
}

bool EditorApp::SaveEntityAsPrefab(Entity root, const fs::path &absPath) {
  if (!scene_.IsAlive(root))
    return false;
  fs::path target = absPath;
  if (target.extension() != ".prefab")
    target += ".prefab";

  std::string err;
  if (!engine::SceneSerializer::SavePrefab(scene_, types_, root, target,
                                           &err)) {
    SetStatus("Falha ao salvar prefab: " + err);
    return false;
  }
  StartAssetScan();
  SetStatus("Prefab salvo: " + target.filename().string());
  return true;
}

// ------------------------------------------------------------------ assets &
// hot reload

bool EditorApp::IsModelPath(const std::string &relPath) {
  const std::string e = LowerExt(relPath);
  return e == ".glb" || e == ".gltf" || e == ".obj" || e == ".iqm";
}

bool EditorApp::IsAudioPath(const std::string &relPath) {
  const std::string e = LowerExt(relPath);
  return e == ".wav" || e == ".ogg" || e == ".mp3" || e == ".flac";
}

void EditorApp::StartAssetScan() {
  if (dbFuture_.valid())
    return;
  dbFuture_ = std::async(std::launch::async, [root = assetsRoot_] {
    return engine::AssetDatabase::Build(root);
  });
}

void EditorApp::PollAssetScan() {
  if (!dbFuture_.valid())
    return;
  if (dbFuture_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return;
  db_ = dbFuture_.get();
  assetFilterDirty_ = true;
  for (auto it = models_.begin(); it != models_.end();) {
    it = it->second.valid ? std::next(it) : models_.erase(it);
  }
  modelsDirty_ = true;
  viewportDirty_ = true;
}

void EditorApp::PollAssetWatcher() {
  if (watchFuture_.valid()) {
    if (watchFuture_.wait_for(std::chrono::seconds(0)) !=
        std::future_status::ready)
      return;
    engine::AssetSnapshot next = watchFuture_.get();
    if (watchInitialized_) {
      const engine::AssetChanges diff =
          engine::AssetWatcher::Diff(watchSnap_, next);
      if (!diff.Empty()) {
        if (!diff.added.empty() || !diff.removed.empty())
          StartAssetScan();
        for (const std::string &rel : diff.modified) {
          ReloadModelByRelPath(rel);
          if (preview_.relPath == rel)
            SelectAssetForPreview(preview_.guid);
        }
        if (!diff.modified.empty()) {
          SetStatus(
              "Hot reload: " + diff.modified.front() +
              (diff.modified.size() > 1
                   ? " (+" + std::to_string(diff.modified.size() - 1) + ")"
                   : ""));
        }
      }
    }
    watchSnap_ = std::move(next);
    watchInitialized_ = true;
    return;
  }

  const double now = GetTime();
  if (now - lastWatchScan_ >= kWatchIntervalSec) {
    lastWatchScan_ = now;
    watchFuture_ = std::async(std::launch::async, [root = assetsRoot_] {
      return engine::AssetWatcher::Scan(root);
    });
  }
}

void EditorApp::PollDroppedFiles() {
  if (!IsFileDropped())
    return;
  FilePathList dropped = LoadDroppedFiles();
  std::vector<fs::path> files;
  files.reserve(dropped.count);
  for (unsigned int i = 0; i < dropped.count; ++i) {
    if (dropped.paths[i] && dropped.paths[i][0] != '\0') {
      files.emplace_back(dropped.paths[i]);
    }
  }
  UnloadDroppedFiles(dropped);
  if (!files.empty())
    ImportAssetFiles(std::move(files));
}

void EditorApp::OpenImportDialog() {
  if (importFuture_.valid())
    return;
  const char *pattern =
      "*.glb;*.gltf;*.obj;*.iqm;*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.wav;*.ogg;*."
      "mp3;*.flac;*.ttf;*.otf;*.fs;*.vs;*.glsl;*.scene;*.prefab";
  std::vector<fs::path> chosen = engine::OpenFileDialog(
      "Importar Assets para o Projeto", "Assets suportados", pattern, true);
  if (!chosen.empty())
    ImportAssetFiles(std::move(chosen));
}

void EditorApp::ImportAssetFiles(std::vector<fs::path> files) {
  if (files.empty())
    return;
  if (importFuture_.valid()) {
    SetStatus("Aguarde a importação em andamento terminar");
    return;
  }

  SetStatus("Importando " + std::to_string(files.size()) + " arquivo(s)...");
  importFuture_ = std::async(
      std::launch::async,
      [root = assetsRoot_, curFolder = currentFolder_,
       list = std::move(files)]() -> ImportResult {
        ImportResult res;
        std::error_code ec;
        const fs::path canonRoot = fs::weakly_canonical(root, ec);

        auto categoryFolder = [](const fs::path &ext) -> const char * {
          std::string e = ext.string();
          std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
          });
          if (e == ".glb" || e == ".gltf" || e == ".obj" || e == ".iqm")
            return "models";
          if (e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".tga" ||
              e == ".bmp")
            return "textures";
          if (e == ".wav" || e == ".ogg" || e == ".mp3" || e == ".flac")
            return "audio";
          if (e == ".ttf" || e == ".otf")
            return "fonts";
          if (e == ".fs" || e == ".vs" || e == ".glsl")
            return "shaders";
          if (e == ".scene")
            return "scenes";
          if (e == ".prefab")
            return "prefabs";
          return "";
        };

        auto isInsideRoot = [&](const fs::path &p) -> bool {
          const fs::path cp = fs::weakly_canonical(p, ec);
          if (ec)
            return false;
          const auto rel = fs::relative(cp, canonRoot, ec);
          return !ec && !rel.empty() && rel.native().rfind(L"..", 0) != 0;
        };

        // Copia dependências externas referenciadas por .gltf (buffers .bin e
        // imagens) preservando caminhos relativos.
        auto copyGltfDependencies = [&](const fs::path &srcGltf,
                                        const fs::path &dstDir) {
          std::string text;
          if (!engine::ReadFileToString(srcGltf, text))
            return;
          nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
          if (j.is_discarded() || !j.is_object())
            return;

          const fs::path srcDir = srcGltf.parent_path();
          auto copyUriList = [&](const char *key) {
            auto it = j.find(key);
            if (it == j.end() || !it->is_array())
              return;
            for (const auto &item : *it) {
              if (!item.is_object())
                continue;
              auto uit = item.find("uri");
              if (uit == item.end() || !uit->is_string())
                continue;
              const std::string uri = uit->get<std::string>();
              if (uri.empty() || uri.rfind("data:", 0) == 0)
                continue;
              const fs::path rel(uri);
              if (rel.is_absolute())
                continue;
              const fs::path depSrc = srcDir / rel;
              if (!fs::is_regular_file(depSrc, ec))
                continue;
              const fs::path depDst = dstDir / rel;
              fs::create_directories(depDst.parent_path(), ec);
              ec.clear();
              fs::copy_file(depSrc, depDst,
                            fs::copy_options::overwrite_existing, ec);
            }
          };
          copyUriList("buffers");
          copyUriList("images");
        };

        for (const fs::path &src : list) {
          if (!fs::is_regular_file(src, ec) ||
              !engine::AssetDatabase::IsAssetExtension(src.extension())) {
            ++res.skipped;
            continue;
          }
          if (isInsideRoot(src)) {
            ++res.imported;
            continue; // já está em assets/: não duplica
          }

          std::string extLower = src.extension().string();
          std::transform(extLower.begin(), extLower.end(), extLower.begin(),
                         [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                         });

          const std::string stem = src.stem().string();
          const std::string ext = src.extension().string();

          // Se o usuário estiver dentro de uma pasta personalizada, importa
          // nela; na raiz, organiza por categoria.
          fs::path destDir = curFolder.empty()
                                 ? (root / categoryFolder(src.extension()))
                                 : (root / curFolder);
          if (extLower == ".gltf")
            destDir /= stem;
          fs::create_directories(destDir, ec);

          fs::path dst = destDir / (stem + ext);
          if (extLower != ".gltf") {
            for (int n = 1; fs::exists(dst, ec) && n < 1000; ++n) {
              dst = destDir / (stem + "_" + std::to_string(n) + ext);
            }
          }

          ec.clear();
          const auto opts = (extLower == ".gltf")
                                ? fs::copy_options::overwrite_existing
                                : fs::copy_options::none;
          fs::copy_file(src, dst, opts, ec);
          if (ec) {
            ++res.failed;
          } else {
            if (extLower == ".gltf")
              copyGltfDependencies(src, destDir);
            ++res.imported;
          }
        }
        return res;
      });
}

void EditorApp::PollAssetImport() {
  if (!importFuture_.valid())
    return;
  if (importFuture_.wait_for(std::chrono::seconds(0)) !=
      std::future_status::ready)
    return;
  const ImportResult res = importFuture_.get();
  if (res.imported > 0)
    StartAssetScan();

  std::string msg;
  if (res.imported > 0)
    msg = "Importado(s) " + std::to_string(res.imported) + " asset(s)";
  if (res.skipped > 0)
    msg += (msg.empty() ? "" : " | ") + std::to_string(res.skipped) +
           " ignorado(s)";
  if (res.failed > 0)
    msg +=
        (msg.empty() ? "" : " | ") + std::to_string(res.failed) + " falha(s)";
  if (!msg.empty())
    SetStatus(std::move(msg));
}

bool EditorApp::CreateAssetFolder(const std::string &parentRel,
                                  const std::string &folderName) {
  if (folderName.empty() || folderName.find('/') != std::string::npos ||
      folderName.find('\\') != std::string::npos || folderName == "." ||
      folderName == "..") {
    SetStatus("Nome de pasta inválido");
    return false;
  }
  const fs::path target = parentRel.empty()
                              ? (assetsRoot_ / folderName)
                              : (assetsRoot_ / parentRel / folderName);
  std::error_code ec;
  if (!fs::create_directories(target, ec) && ec) {
    SetStatus("Falha ao criar pasta");
    return false;
  }
  assetFilterDirty_ = true;
  SetStatus("Pasta criada: " + folderName);
  return true;
}

bool EditorApp::MoveAssetToFolder(AssetGuid guid,
                                  const std::string &targetFolderRel) {
  const auto *entry = db_.Find(guid);
  if (!entry)
    return false;

  const fs::path srcFile = assetsRoot_ / entry->relPath;
  const fs::path targetDir =
      targetFolderRel.empty() ? assetsRoot_ : (assetsRoot_ / targetFolderRel);
  std::error_code ec;
  fs::create_directories(targetDir, ec);

  // Se for um .gltf dentro de uma pasta bundle dedicada (ex:
  // models/Hero/Hero.gltf), move a pasta inteira com .bin e texturas!
  const std::string ext = LowerExt(entry->relPath);
  const fs::path parentDir = srcFile.parent_path();
  const bool isGltfBundle = (ext == ".gltf") && (parentDir != assetsRoot_) &&
                            (parentDir.filename() == srcFile.stem());

  if (isGltfBundle) {
    const fs::path dstBundle = targetDir / parentDir.filename();
    if (fs::weakly_canonical(parentDir, ec) ==
        fs::weakly_canonical(dstBundle, ec))
      return false;
    if (fs::exists(dstBundle, ec)) {
      SetStatus("Já existe uma pasta com esse nome no destino");
      return false;
    }
    fs::rename(parentDir, dstBundle, ec);
    if (ec) {
      SetStatus("Não foi possível mover o pacote glTF");
      return false;
    }
  } else {
    const fs::path dstFile = targetDir / srcFile.filename();
    if (fs::weakly_canonical(srcFile, ec) == fs::weakly_canonical(dstFile, ec))
      return false;
    if (fs::exists(dstFile, ec)) {
      SetStatus("Já existe um arquivo com esse nome no destino");
      return false;
    }
    fs::rename(srcFile, dstFile, ec);
    if (ec) {
      SetStatus("Não foi possível mover o arquivo");
      return false;
    }
    // Move o .meta junto para preservar o GUID em todas as cenas!
    const fs::path srcMeta = WithSuffix(srcFile, ".meta");
    const fs::path dstMeta = WithSuffix(dstFile, ".meta");
    if (fs::exists(srcMeta, ec)) {
      ec.clear();
      fs::rename(srcMeta, dstMeta, ec);
    }
  }

  StartAssetScan();
  SetStatus("Asset movido para " + (targetFolderRel.empty()
                                        ? std::string("assets/")
                                        : targetFolderRel));
  return true;
}

bool EditorApp::RenameAsset(AssetGuid guid, const std::string &newName) {
  if (newName.empty() || newName.find('/') != std::string::npos ||
      newName.find('\\') != std::string::npos || newName == "." ||
      newName == "..") {
    SetStatus("Nome inválido");
    return false;
  }
  const auto *entry = db_.Find(guid);
  if (!entry)
    return false;

  const fs::path srcFile = assetsRoot_ / entry->relPath;
  const std::string ext = srcFile.extension().string();
  const std::string extLower = LowerExt(entry->relPath);
  const fs::path parentDir = srcFile.parent_path();
  const bool isGltfBundle = (extLower == ".gltf") &&
                            (parentDir != assetsRoot_) &&
                            (parentDir.filename() == srcFile.stem());

  // Mantém a extensão original se o usuário digitou apenas o nome base.
  std::string finalStem = newName;
  if (fs::path(newName).extension() == ext) {
    finalStem = fs::path(newName).stem().string();
  }
  if (finalStem.empty()) {
    SetStatus("Nome inválido");
    return false;
  }

  if (preview_.guid == guid)
    StopAudioPreview();
  auto mit = models_.find(guid.value);
  if (mit != models_.end()) {
    if (mit->second.handle.IsValid())
      ctx_->assets.Release(mit->second.handle);
    models_.erase(mit);
  }

  std::error_code ec;
  if (isGltfBundle) {
    const fs::path dstBundle = parentDir.parent_path() / finalStem;
    if (fs::exists(dstBundle, ec)) {
      SetStatus("Já existe um pacote com esse nome");
      return false;
    }
    const fs::path renamedGltf = parentDir / (finalStem + ext);
    fs::rename(srcFile, renamedGltf, ec);
    if (ec) {
      SetStatus("Falha ao renomear .gltf");
      return false;
    }
    const fs::path srcMeta = WithSuffix(srcFile, ".meta");
    if (fs::exists(srcMeta, ec)) {
      ec.clear();
      fs::rename(srcMeta, WithSuffix(renamedGltf, ".meta"), ec);
    }
    ec.clear();
    fs::rename(parentDir, dstBundle, ec);
    if (ec) {
      SetStatus("Falha ao renomear pasta do pacote glTF");
      return false;
    }
  } else {
    const fs::path dstFile = parentDir / (finalStem + ext);
    if (fs::exists(dstFile, ec)) {
      SetStatus("Já existe um arquivo com esse nome");
      return false;
    }
    fs::rename(srcFile, dstFile, ec);
    if (ec) {
      SetStatus("Falha ao renomear arquivo");
      return false;
    }
    const fs::path srcMeta = WithSuffix(srcFile, ".meta");
    if (fs::exists(srcMeta, ec)) {
      ec.clear();
      fs::rename(srcMeta, WithSuffix(dstFile, ".meta"), ec);
    }
  }

  modelsDirty_ = true;
  StartAssetScan();
  SetStatus("Asset renomeado para " + finalStem + ext);
  return true;
}

bool EditorApp::DeleteAsset(AssetGuid guid) {
  const auto *entry = db_.Find(guid);
  if (!entry)
    return false;

  if (preview_.guid == guid) {
    StopAudioPreview();
    preview_ = AssetPreviewState{};
  }
  auto mit = models_.find(guid.value);
  if (mit != models_.end()) {
    if (mit->second.handle.IsValid())
      ctx_->assets.Release(mit->second.handle);
    models_.erase(mit);
  }

  const fs::path srcFile = assetsRoot_ / entry->relPath;
  const std::string extLower = LowerExt(entry->relPath);
  const fs::path parentDir = srcFile.parent_path();
  const bool isGltfBundle = (extLower == ".gltf") &&
                            (parentDir != assetsRoot_) &&
                            (parentDir.filename() == srcFile.stem());

  std::error_code ec;
  if (isGltfBundle) {
    fs::remove_all(parentDir, ec);
    if (ec) {
      SetStatus("Falha ao deletar pacote glTF");
      return false;
    }
  } else {
    fs::remove(srcFile, ec);
    if (ec) {
      SetStatus("Falha ao deletar arquivo");
      return false;
    }
    ec.clear();
    fs::remove(WithSuffix(srcFile, ".meta"), ec);
  }

  viewportDirty_ = true;
  modelsDirty_ = true;
  StartAssetScan();
  SetStatus("Asset deletado");
  return true;
}

bool EditorApp::RenameAssetFolder(const std::string &folderRel,
                                  const std::string &newName) {
  if (folderRel.empty() || newName.empty() ||
      newName.find('/') != std::string::npos ||
      newName.find('\\') != std::string::npos || newName == "." ||
      newName == "..") {
    SetStatus("Nome de pasta inválido");
    return false;
  }
  const fs::path srcDir = assetsRoot_ / folderRel;
  const fs::path dstDir = srcDir.parent_path() / newName;
  std::error_code ec;
  if (fs::exists(dstDir, ec)) {
    SetStatus("Já existe uma pasta com esse nome");
    return false;
  }
  StopAudioPreview();
  fs::rename(srcDir, dstDir, ec);
  if (ec) {
    SetStatus("Falha ao renomear pasta");
    return false;
  }

  const std::string newRel =
      fs::relative(dstDir, assetsRoot_, ec).generic_string();
  if (!ec) {
    if (currentFolder_ == folderRel)
      currentFolder_ = newRel;
    else if (currentFolder_.rfind(folderRel + "/", 0) == 0) {
      currentFolder_ = newRel + currentFolder_.substr(folderRel.size());
    }
  }
  StartAssetScan();
  SetStatus("Pasta renomeada para " + newName);
  return true;
}

bool EditorApp::DeleteAssetFolder(const std::string &folderRel) {
  if (folderRel.empty())
    return false;
  StopAudioPreview();
  preview_ = AssetPreviewState{};
  ReleaseAllModels();

  std::error_code ec;
  fs::remove_all(assetsRoot_ / folderRel, ec);
  if (ec) {
    SetStatus("Falha ao deletar pasta");
    modelsDirty_ = true;
    return false;
  }

  if (currentFolder_ == folderRel ||
      currentFolder_.rfind(folderRel + "/", 0) == 0) {
    currentFolder_ = fs::path(folderRel).parent_path().generic_string();
  }
  modelsDirty_ = true;
  viewportDirty_ = true;
  StartAssetScan();
  SetStatus("Pasta deletada");
  return true;
}

void EditorApp::ClearAllOcclusionMasks() {
  for (auto &[_, entry] : occlusionMasks_) {
    engine::RenderingServer::UnloadOcclusionMaskGPU(entry.mask);
  }
  occlusionMasks_.clear();
}

void EditorApp::ClearOcclusionMasksForGuid(AssetGuid guid) {
  for (auto it = occlusionMasks_.begin(); it != occlusionMasks_.end();) {
    const auto &refs = it->second.referencedGuids;
    if (std::find(refs.begin(), refs.end(), guid.value) != refs.end()) {
      engine::RenderingServer::UnloadOcclusionMaskGPU(it->second.mask);
      it = occlusionMasks_.erase(it);
    } else {
      ++it;
    }
  }
}

void EditorApp::ReleaseAllModels() {
  ClearAllOcclusionMasks();
  for (auto &[_, rc] : remappedClips_) {
    if (rc.valid)
      engine::RenderingServer::UnloadRemappedAnimation(rc.anim);
  }
  remappedClips_.clear();
  for (auto &[_, as] : animSets_) {
    if (as.anims && as.count > 0)
      UnloadModelAnimations(as.anims, as.count);
  }
  animSets_.clear();
  if (!ctx_)
    return;
  for (auto &[_, mi] : models_) {
    if (mi.handle.IsValid())
      ctx_->assets.Release(mi.handle);
  }
  models_.clear();
}

void EditorApp::ReloadModelByRelPath(const std::string &relPath) {
  if (!IsModelPath(relPath))
    return;
  const AssetGuid guid = db_.GuidOf(relPath);
  if (!guid.IsValid())
    return;

  // Limpa caches de animação e máscaras de oclusão ligados a este asset
  ClearOcclusionMasksForGuid(guid);
  auto ait = animSets_.find(guid.value);
  if (ait != animSets_.end()) {
    if (ait->second.anims && ait->second.count > 0)
      UnloadModelAnimations(ait->second.anims, ait->second.count);
    animSets_.erase(ait);
  }
  const std::string guidStr = guid.ToString();
  for (auto it = remappedClips_.begin(); it != remappedClips_.end();) {
    if (it->first.find(guidStr) != std::string::npos) {
      if (it->second.valid)
        engine::RenderingServer::UnloadRemappedAnimation(it->second.anim);
      it = remappedClips_.erase(it);
    } else {
      ++it;
    }
  }

  auto it = models_.find(guid.value);
  if (it == models_.end())
    return;
  if (it->second.handle.IsValid())
    ctx_->assets.Release(it->second.handle);
  models_.erase(it);
  modelsDirty_ = true;
  viewportDirty_ = true;
}

void EditorApp::EnsureModelsLoaded() {
  modelsDirty_ = false;
  const bool scanPending = dbFuture_.valid();

  auto loadGuid = [&](AssetGuid guid) {
    if (!guid.IsValid() || models_.count(guid.value) != 0)
      return;
    const auto *entry = db_.Find(guid);
    if (!entry) {
      if (scanPending)
        modelsDirty_ = true;
      else
        models_[guid.value] = ModelInfo{};
      return;
    }
    ModelInfo info;
    const std::string abs = (assetsRoot_ / entry->relPath).string();
    info.handle = ctx_->renderer.LoadStaticModel(abs.c_str());
    if (info.handle.IsValid()) {
      if (Model *m = ctx_->assets.GetModel(info.handle)) {
        info.bounds = GetModelBoundingBox(*m);
        info.meshCount = m->meshCount;
        info.materialCount = m->materialCount;
        info.boneCount = m->boneCount;
        for (int i = 0; i < m->meshCount; ++i)
          info.triangleCount += m->meshes[i].triangleCount;
        if (m->bones && m->boneCount > 0) {
          info.boneNames.reserve(static_cast<size_t>(m->boneCount));
          for (int b = 0; b < m->boneCount; ++b) {
            info.boneNames.emplace_back(m->bones[b].name[0]
                                            ? m->bones[b].name
                                            : ("Bone_" + std::to_string(b)));
          }
        }
        const Vector3 a = info.bounds.min;
        const Vector3 b = info.bounds.max;
        const float mx = std::max(std::fabs(a.x), std::fabs(b.x));
        const float my = std::max(std::fabs(a.y), std::fabs(b.y));
        const float mz = std::max(std::fabs(a.z), std::fabs(b.z));
        info.pivotRadius = std::sqrt(mx * mx + my * my + mz * mz);
        info.valid = true;
      }
    }
    if (!info.valid) {
      engine::CrashLog::Log(
          "editor", ("não foi possível carregar o modelo: " + abs).c_str());
    }
    models_[guid.value] = std::move(info);
  };

  scene_.ForEach<MeshRenderer>(
      [&](Entity, MeshRenderer &mr) { loadGuid(mr.model); });
  scene_.ForEach<SkinnedMeshRenderer>(
      [&](Entity, SkinnedMeshRenderer &smr) { loadGuid(smr.model); });
}

const EditorApp::ModelInfo *EditorApp::GetModelInfo(AssetGuid guid) const {
  auto it = models_.find(guid.value);
  return (it != models_.end() && it->second.valid) ? &it->second : nullptr;
}

void EditorApp::StopAudioPreview() {
  if (preview_.audioLoaded) {
    StopMusicStream(preview_.audioStream);
    UnloadMusicStream(preview_.audioStream);
    preview_.audioStream = Music{};
    preview_.audioLoaded = false;
    preview_.audioPlaying = false;
  }
}

void EditorApp::SelectAssetForPreview(AssetGuid guid) {
  StopAudioPreview();
  preview_ = AssetPreviewState{};
  const auto *entry = db_.Find(guid);
  if (!entry)
    return;

  preview_.guid = guid;
  preview_.relPath = entry->relPath;
  preview_.isModel = IsModelPath(entry->relPath);
  preview_.isAudio = IsAudioPath(entry->relPath);

  const std::string abs = (assetsRoot_ / entry->relPath).string();
  if (preview_.isModel) {
    // Garante metadados carregados no cache de modelos
    if (models_.count(guid.value) == 0) {
      ModelInfo info;
      info.handle = ctx_->renderer.LoadStaticModel(abs.c_str());
      if (info.handle.IsValid()) {
        if (Model *m = ctx_->assets.GetModel(info.handle)) {
          info.bounds = GetModelBoundingBox(*m);
          info.meshCount = m->meshCount;
          info.materialCount = m->materialCount;
          for (int i = 0; i < m->meshCount; ++i)
            info.triangleCount += m->meshes[i].triangleCount;
          const Vector3 a = info.bounds.min, b = info.bounds.max;
          const float mx = std::max(std::fabs(a.x), std::fabs(b.x));
          const float my = std::max(std::fabs(a.y), std::fabs(b.y));
          const float mz = std::max(std::fabs(a.z), std::fabs(b.z));
          info.pivotRadius = std::sqrt(mx * mx + my * my + mz * mz);
          info.valid = true;
        }
      }
      models_[guid.value] = info;
    }
    // Só tenta ler animações se o modelo carregou com geometria válida (evita
    // crash em .gltf sem .bin).
    const auto mit = models_.find(guid.value);
    const std::string ext = LowerExt(entry->relPath);
    if (mit != models_.end() && mit->second.valid &&
        (ext == ".glb" || ext == ".gltf" || ext == ".iqm")) {
      int count = 0;
      ModelAnimation *anims = LoadModelAnimations(abs.c_str(), &count);
      if (anims && count > 0) {
        preview_.animCount = count;
        for (int i = 0; i < count; ++i) {
          preview_.animNames.emplace_back(
              anims[i].name[0] ? anims[i].name : ("Clip " + std::to_string(i)));
        }
        UnloadModelAnimations(anims, count);
      }
    }
  } else if (preview_.isAudio && ctx_->audio.IsReady()) {
    Music m = LoadMusicStream(abs.c_str());
    if (m.ctxData != nullptr) {
      m.looping = false;
      preview_.audioStream = m;
      preview_.audioLoaded = true;
    }
  }
}

// ------------------------------------------------------------------ animação,
// skinning e bone sockets

AssetGuid EditorApp::ResolveAnimSetGuid(Entity e, const Animator &anim) const {
  if (anim.animationSet.IsValid())
    return anim.animationSet;
  if (const SkinnedMeshRenderer *smr = scene_.Get<SkinnedMeshRenderer>(e)) {
    if (smr->model.IsValid())
      return smr->model;
  }
  if (const MeshRenderer *mr = scene_.Get<MeshRenderer>(e)) {
    if (mr->model.IsValid())
      return mr->model;
  }
  return AssetGuid{};
}

const EditorApp::AnimSetCache *
EditorApp::GetOrLoadAnimSet(AssetGuid animSetGuid) {
  if (!animSetGuid.IsValid())
    return nullptr;
  auto it = animSets_.find(animSetGuid.value);
  if (it != animSets_.end())
    return it->second.valid ? &it->second : nullptr;

  AnimSetCache cache;
  const auto *entry = db_.Find(animSetGuid);
  if (entry && IsModelPath(entry->relPath)) {
    const std::string ext = LowerExt(entry->relPath);
    if (ext == ".glb" || ext == ".gltf" || ext == ".iqm") {
      const std::string abs = (assetsRoot_ / entry->relPath).string();
      int count = 0;
      ModelAnimation *anims = LoadModelAnimations(abs.c_str(), &count);
      if (anims && count > 0) {
        cache.anims = anims;
        cache.count = count;
        cache.clipNames.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
          cache.clipNames.emplace_back(
              anims[i].name[0] ? anims[i].name : ("Clip " + std::to_string(i)));
        }
        cache.valid = true;
      }
    }
  }
  auto [insIt, _] = animSets_.emplace(animSetGuid.value, std::move(cache));
  return insIt->second.valid ? &insIt->second : nullptr;
}

const ModelAnimation *
EditorApp::FindClipInSet(const AnimSetCache &set,
                         const std::string &clipName) const {
  if (!set.valid || !set.anims || set.count <= 0)
    return nullptr;
  if (!clipName.empty()) {
    for (int i = 0; i < set.count; ++i) {
      if (set.clipNames[static_cast<size_t>(i)] == clipName)
        return &set.anims[i];
    }
  }
  return &set.anims[0];
}

const ModelAnimation *EditorApp::GetOrRemapClip(AssetGuid modelGuid,
                                                AssetGuid animSetGuid,
                                                const std::string &clipName,
                                                const Model &model,
                                                const ModelAnimation &src) {
  const std::string key =
      modelGuid.ToString() + ":" + animSetGuid.ToString() + ":" + clipName;
  auto it = remappedClips_.find(key);
  if (it != remappedClips_.end())
    return it->second.valid ? &it->second.anim : nullptr;

  RemappedClipCache rc;
  rc.valid =
      engine::RenderingServer::RemapAnimationToModel(model, src, rc.anim);
  auto [insIt, _] = remappedClips_.emplace(key, std::move(rc));
  return insIt->second.valid ? &insIt->second.anim : nullptr;
}

int EditorApp::ComputeAnimFrame(const Animator &anim,
                                const ModelAnimation &clip) const {
  if (clip.frameCount <= 1)
    return 0;
  const float raw = anim.timeSec * kAnimFps;
  if (anim.loop) {
    int f = static_cast<int>(std::floor(raw)) % clip.frameCount;
    if (f < 0)
      f += clip.frameCount;
    return f;
  }
  return std::clamp(static_cast<int>(std::floor(raw)), 0, clip.frameCount - 1);
}

const engine::ModelOcclusionMask *
EditorApp::GetOrBuildOcclusionMask(Entity baseEntity, AssetGuid baseModelGuid,
                                   const Model &baseModel) {
  constexpr size_t kMaxOccluders = 16;
  engine::OccluderInput inputs[kMaxOccluders];
  uint64_t occGuids[kMaxOccluders];
  uint32_t occMasks[kMaxOccluders];
  size_t occCount = 0;

  scene_.ForEach<SkinnedMeshRenderer>(
      [&](Entity other, const SkinnedMeshRenderer &otherSmr) {
        if (occCount >= kMaxOccluders)
          return;
        if (other == baseEntity || !otherSmr.visible ||
            !otherSmr.model.IsValid()) {
          return;
        }
        if (!(otherSmr.skeletonSource == baseEntity))
          return;
        const ModelInfo *omi = GetModelInfo(otherSmr.model);
        if (!omi || !omi->valid)
          return;
        const Model *om = ctx_->assets.GetModel(omi->handle);
        if (!om)
          return;
        inputs[occCount] = engine::OccluderInput{
            om, static_cast<uint32_t>(otherSmr.hiddenMeshMask)};
        occGuids[occCount] = otherSmr.model.value;
        occMasks[occCount] = static_cast<uint32_t>(otherSmr.hiddenMeshMask);
        ++occCount;
      });

  if (occCount == 0)
    return nullptr;

  // Chave FNV-1a estável baseada no modelo base e na lista de roupas visíveis
  // (zero alocação no cache hit).
  uint64_t key = 14695981039346656037ull;
  auto mix64 = [&key](uint64_t v) {
    key ^= v;
    key *= 1099511628211ull;
  };
  mix64(baseModelGuid.value);
  mix64(static_cast<uint64_t>(occCount));
  for (size_t i = 0; i < occCount; ++i) {
    mix64(occGuids[i]);
    mix64(occMasks[i]);
  }

  auto it = occlusionMasks_.find(key);
  if (it != occlusionMasks_.end()) {
    return it->second.mask.IsActive() ? &it->second.mask : nullptr;
  }

  OcclusionMaskCacheEntry entry;
  entry.mask = engine::RenderingServer::BuildOcclusionMaskGPU(
      baseModel, inputs, occCount);
  entry.referencedGuids.reserve(occCount + 1);
  entry.referencedGuids.push_back(baseModelGuid.value);
  for (size_t i = 0; i < occCount; ++i) {
    entry.referencedGuids.push_back(occGuids[i]);
  }
  auto [insIt, _] = occlusionMasks_.emplace(key, std::move(entry));
  return insIt->second.mask.IsActive() ? &insIt->second.mask : nullptr;
}

void EditorApp::UpdateAnimators(float dt) {
  bool anyAdvanced = false;
  scene_.ForEach<Animator>([&](Entity e, Animator &anim) {
    if (!anim.playing || std::fabs(anim.speed) < 1e-5f)
      return;
    const AssetGuid setGuid = ResolveAnimSetGuid(e, anim);
    const AnimSetCache *set = GetOrLoadAnimSet(setGuid);
    if (!set)
      return;
    const ModelAnimation *clip = FindClipInSet(*set, anim.currentClip);
    if (!clip || clip->frameCount <= 1)
      return;

    const float duration = static_cast<float>(clip->frameCount - 1) / kAnimFps;
    anim.timeSec += dt * anim.speed;
    if (anim.loop && duration > 1e-4f) {
      anim.timeSec = std::fmod(anim.timeSec, duration);
      if (anim.timeSec < 0.0f)
        anim.timeSec += duration;
    } else {
      anim.timeSec = std::clamp(anim.timeSec, 0.0f, duration);
    }
    anyAdvanced = true;
  });
  if (anyAdvanced)
    viewportDirty_ = true;
}

bool EditorApp::TryGetEntityBoneMatrix(Entity target,
                                       const std::string &boneName,
                                       Matrix &outBoneLocal) {
  if (!target.IsValid() || !scene_.IsAlive(target) || boneName.empty())
    return false;

  const AssetGuid modelGuid = EntityRenderModelGuid(target);
  const ModelInfo *mi = GetModelInfo(modelGuid);
  if (!mi || !mi->valid)
    return false;
  Model *model = ctx_->assets.GetModel(mi->handle);
  if (!model || !model->bones || model->boneCount <= 0)
    return false;

  int boneIdx = -1;
  for (int i = 0; i < model->boneCount; ++i) {
    const std::string bName = model->bones[i].name[0]
                                  ? model->bones[i].name
                                  : ("Bone_" + std::to_string(i));
    if (bName == boneName) {
      boneIdx = i;
      break;
    }
  }
  if (boneIdx < 0)
    return false;

  Transform bt{{0, 0, 0}, QuaternionIdentity(), {1, 1, 1}};
  bool gotPose = false;

  // Resolve o Animator (da própria entidade ou de seu skeletonSource)
  Entity animEntity = target;
  if (const SkinnedMeshRenderer *smr =
          scene_.Get<SkinnedMeshRenderer>(target)) {
    if (smr->skeletonSource.IsValid() && scene_.IsAlive(smr->skeletonSource)) {
      animEntity = smr->skeletonSource;
    }
  }
  if (const Animator *anim = scene_.Get<Animator>(animEntity)) {
    const AssetGuid setGuid = ResolveAnimSetGuid(animEntity, *anim);
    if (const AnimSetCache *set = GetOrLoadAnimSet(setGuid)) {
      if (const ModelAnimation *srcClip =
              FindClipInSet(*set, anim->currentClip)) {
        const std::string resolvedName =
            anim->currentClip.empty() ? set->clipNames[0] : anim->currentClip;
        if (const ModelAnimation *remapped = GetOrRemapClip(
                modelGuid, setGuid, resolvedName, *model, *srcClip)) {
          const int frame = ComputeAnimFrame(*anim, *remapped);
          if (remapped->framePoses && remapped->framePoses[frame] &&
              boneIdx < remapped->boneCount) {
            bt = remapped->framePoses[frame][boneIdx];
            gotPose = true;
          }
        }
      }
    }
  }

  if (!gotPose && model->bindPose) {
    bt = model->bindPose[boneIdx];
  }

  outBoneLocal = MatrixMultiply(
      MatrixMultiply(MatrixScale(bt.scale.x, bt.scale.y, bt.scale.z),
                     QuaternionToMatrix(bt.rotation)),
      MatrixTranslate(bt.translation.x, bt.translation.y, bt.translation.z));
  return true;
}

Matrix EditorApp::ResolveEntityWorldMatrix(Entity e, int depth) {
  if (depth > 16 || !e.IsValid() || !scene_.IsAlive(e))
    return MatrixIdentity();

  if (const BoneAttachment *ba = scene_.Get<BoneAttachment>(e)) {
    Matrix boneLocal = MatrixIdentity();
    if (TryGetEntityBoneMatrix(ba->targetEntity, ba->boneName, boneLocal)) {
      const Transform3D offsetT{ba->offsetPos, ba->offsetRotDeg,
                                ba->offsetScale};
      const Matrix targetWorld =
          ResolveEntityWorldMatrix(ba->targetEntity, depth + 1);
      return MatrixMultiply(
          MatrixMultiply(engine::LocalMatrix(offsetT), boneLocal), targetWorld);
    }
  }

  const Transform3D *t = scene_.Get<Transform3D>(e);
  Matrix local = t ? engine::LocalMatrix(*t) : MatrixIdentity();
  const Entity parent = scene_.Parent(e);
  if (parent.IsValid()) {
    return MatrixMultiply(local, ResolveEntityWorldMatrix(parent, depth + 1));
  }
  return local;
}

AssetGuid EditorApp::EntityRenderModelGuid(Entity e) const {
  if (const SkinnedMeshRenderer *smr = scene_.Get<SkinnedMeshRenderer>(e)) {
    if (smr->model.IsValid())
      return smr->model;
  }
  if (const MeshRenderer *mr = scene_.Get<MeshRenderer>(e)) {
    if (mr->model.IsValid())
      return mr->model;
  }
  return AssetGuid{};
}

bool EditorApp::HasParentMeshCollider(Entity e) const {
  if (!e.IsValid() || !scene_.IsAlive(e))
    return false;
  const Entity parent = scene_.Parent(e);
  if (!parent.IsValid() || !scene_.IsAlive(parent))
    return false;
  const engine::Collider *col = scene_.Get<engine::Collider>(parent);
  return col && col->shape == static_cast<int>(engine::ColliderShape::Mesh);
}

bool EditorApp::IsMeshColliderAnchorChild(Entity e) const {
  if (!HasParentMeshCollider(e))
    return false;
  const Entity parent = scene_.Parent(e);
  Entity firstMeshChild{};
  scene_.ForEachChild(parent, [&](Entity c) {
    if (!firstMeshChild.IsValid() && EntityRenderModelGuid(c).IsValid())
      firstMeshChild = c;
  });
  return firstMeshChild == e;
}

bool EditorApp::ApplyMagneticSnapToChild(Entity e, bool forceSnap) {
  if (!HasParentMeshCollider(e))
    return false;
  // A peça âncora (primeiro filho com mesh) move livremente e arrasta as demais
  if (!forceSnap && IsMeshColliderAnchorChild(e))
    return false;

  Transform3D *t = scene_.Get<Transform3D>(e);
  const ModelInfo *mi = GetModelInfo(EntityRenderModelGuid(e));
  if (!t || !mi || !mi->valid)
    return false;

  // Calcula AABB local rotacionado/escalado (sem translação) de um filho
  auto computeRelBounds = [](const Transform3D &tr, const BoundingBox &bb,
                             Vector3 &outMin, Vector3 &outMax) {
    const Matrix sr = MatrixMultiply(
        MatrixScale(tr.scale.x, tr.scale.y, tr.scale.z),
        QuaternionToMatrix(QuaternionFromEuler(tr.rotationDeg.x * DEG2RAD,
                                               tr.rotationDeg.y * DEG2RAD,
                                               tr.rotationDeg.z * DEG2RAD)));
    outMin = {1e9f, 1e9f, 1e9f};
    outMax = {-1e9f, -1e9f, -1e9f};
    const float xs[2] = {bb.min.x, bb.max.x};
    const float ys[2] = {bb.min.y, bb.max.y};
    const float zs[2] = {bb.min.z, bb.max.z};
    for (float x : xs) {
      for (float y : ys) {
        for (float z : zs) {
          const Vector3 p = Vector3Transform({x, y, z}, sr);
          outMin.x = std::min(outMin.x, p.x);
          outMin.y = std::min(outMin.y, p.y);
          outMin.z = std::min(outMin.z, p.z);
          outMax.x = std::max(outMax.x, p.x);
          outMax.y = std::max(outMax.y, p.y);
          outMax.z = std::max(outMax.z, p.z);
        }
      }
    }
  };

  Vector3 eMin{}, eMax{};
  computeRelBounds(*t, mi->bounds, eMin, eMax);
  const float eWidth = std::max(0.05f, eMax.x - eMin.x);
  const float eHeight = std::max(0.05f, eMax.y - eMin.y);
  const float eDepth = std::max(0.05f, eMax.z - eMin.z);

  struct SiblingBox {
    Vector3 pos;
    Vector3 wMin;
    Vector3 wMax;
  };
  std::vector<SiblingBox> siblings;
  const Entity parent = scene_.Parent(e);
  scene_.ForEachChild(parent, [&](Entity sib) {
    if (sib == e)
      return;
    const Transform3D *st = scene_.Get<Transform3D>(sib);
    const ModelInfo *smi = GetModelInfo(EntityRenderModelGuid(sib));
    if (!st || !smi || !smi->valid)
      return;
    Vector3 sMin{}, sMax{};
    computeRelBounds(*st, smi->bounds, sMin, sMax);
    siblings.push_back(SiblingBox{st->position, Vector3Add(st->position, sMin),
                                  Vector3Add(st->position, sMax)});
  });

  if (siblings.empty())
    return false;

  // Verifica se uma posição candidata sobrepõe significativamente algum irmão
  auto overlapsAny = [&](Vector3 candPos) -> bool {
    const Vector3 cMin = Vector3Add(candPos, eMin);
    const Vector3 cMax = Vector3Add(candPos, eMax);
    constexpr float kEps = 0.02f;
    for (const auto &sb : siblings) {
      const bool ox = (cMin.x < sb.wMax.x - kEps) && (cMax.x > sb.wMin.x + kEps);
      const bool oy = (cMin.y < sb.wMax.y - kEps) && (cMax.y > sb.wMin.y + kEps);
      const bool oz = (cMin.z < sb.wMax.z - kEps) && (cMax.z > sb.wMin.z + kEps);
      if (ox && oy && oz)
        return true;
    }
    return false;
  };

  // Raio magnético real: se o usuário afastar a peça além do raio, ela solta
  // e se move livremente para qualquer lugar!
  const float snapRadius =
      std::clamp(std::max(eWidth, eDepth) * 0.35f, 0.25f, 0.85f);
  const float maxDistSq =
      forceSnap ? std::numeric_limits<float>::max() : (snapRadius * snapRadius);

  Vector3 bestPos = t->position;
  float bestDistSq = maxDistSq;
  bool found = false;

  for (const auto &sb : siblings) {
    const Vector3 cands[6] = {
        {sb.wMax.x - eMin.x, sb.pos.y, sb.pos.z}, // +X colado
        {sb.wMin.x - eMax.x, sb.pos.y, sb.pos.z}, // -X colado
        {sb.pos.x, sb.pos.y, sb.wMax.z - eMin.z}, // +Z colado
        {sb.pos.x, sb.pos.y, sb.wMin.z - eMax.z}, // -Z colado
        {sb.pos.x, sb.wMax.y - eMin.y, sb.pos.z}, // +Y colado (empilhado)
        {sb.pos.x, sb.wMin.y - eMax.y, sb.pos.z}, // -Y colado
    };
    const int count = forceSnap ? 4 : 6;
    for (int i = 0; i < count; ++i) {
      if (i >= 4 && std::fabs(t->position.y - sb.pos.y) < eHeight * 0.5f)
        continue;
      if (overlapsAny(cands[i]))
        continue;
      const float d2 = Vector3DistanceSqr(t->position, cands[i]);
      if (d2 <= bestDistSq) {
        bestDistSq = d2;
        bestPos = cands[i];
        found = true;
      }
    }
  }

  if (found) {
    t->position = bestPos;
    return true;
  }
  return false;
}

void EditorApp::MoveConnectedMagneticSiblings(Entity anchor,
                                              Vector3 anchorPrevPos,
                                              Vector3 delta) {
  if (!IsMeshColliderAnchorChild(anchor) || Vector3LengthSqr(delta) < 1e-10f)
    return;

  const Entity parent = scene_.Parent(anchor);
  struct Node {
    Entity e;
    Vector3 wMin;
    Vector3 wMax;
  };
  std::vector<Node> nodes;

  auto buildBox = [](const Transform3D &tr, Vector3 overridePos,
                     const BoundingBox &bb, Vector3 &outMin, Vector3 &outMax) {
    const Matrix sr = MatrixMultiply(
        MatrixScale(tr.scale.x, tr.scale.y, tr.scale.z),
        QuaternionToMatrix(QuaternionFromEuler(tr.rotationDeg.x * DEG2RAD,
                                               tr.rotationDeg.y * DEG2RAD,
                                               tr.rotationDeg.z * DEG2RAD)));
    outMin = {1e9f, 1e9f, 1e9f};
    outMax = {-1e9f, -1e9f, -1e9f};
    const float xs[2] = {bb.min.x, bb.max.x};
    const float ys[2] = {bb.min.y, bb.max.y};
    const float zs[2] = {bb.min.z, bb.max.z};
    for (float x : xs) {
      for (float y : ys) {
        for (float z : zs) {
          const Vector3 p = Vector3Add(overridePos, Vector3Transform({x, y, z}, sr));
          outMin.x = std::min(outMin.x, p.x);
          outMin.y = std::min(outMin.y, p.y);
          outMin.z = std::min(outMin.z, p.z);
          outMax.x = std::max(outMax.x, p.x);
          outMax.y = std::max(outMax.y, p.y);
          outMax.z = std::max(outMax.z, p.z);
        }
      }
    }
  };

  size_t anchorIdx = 0;
  scene_.ForEachChild(parent, [&](Entity c) {
    const Transform3D *ct = scene_.Get<Transform3D>(c);
    const ModelInfo *cmi = GetModelInfo(EntityRenderModelGuid(c));
    if (!ct || !cmi || !cmi->valid)
      return;
    Vector3 mn{}, mx{};
    const Vector3 pos = (c == anchor) ? anchorPrevPos : ct->position;
    buildBox(*ct, pos, cmi->bounds, mn, mx);
    if (c == anchor)
      anchorIdx = nodes.size();
    nodes.push_back(Node{c, mn, mx});
  });

  if (nodes.size() <= 1)
    return;

  // BFS de componentes conectados: todas as peças encostadas (tolerância 5 cm)
  // seguem a peça âncora mantendo o encaixe perfeito; peças soltas longe ficam.
  constexpr float kTouchTol = 0.05f;
  auto touching = [](const Node &a, const Node &b) -> bool {
    const bool ox =
        (a.wMin.x <= b.wMax.x + kTouchTol) && (a.wMax.x >= b.wMin.x - kTouchTol);
    const bool oy =
        (a.wMin.y <= b.wMax.y + kTouchTol) && (a.wMax.y >= b.wMin.y - kTouchTol);
    const bool oz =
        (a.wMin.z <= b.wMax.z + kTouchTol) && (a.wMax.z >= b.wMin.z - kTouchTol);
    return ox && oy && oz;
  };

  std::vector<uint8_t> visited(nodes.size(), 0);
  std::vector<size_t> queue;
  visited[anchorIdx] = 1;
  queue.push_back(anchorIdx);
  for (size_t qi = 0; qi < queue.size(); ++qi) {
    const size_t u = queue[qi];
    for (size_t v = 0; v < nodes.size(); ++v) {
      if (!visited[v] && touching(nodes[u], nodes[v])) {
        visited[v] = 1;
        queue.push_back(v);
      }
    }
  }

  for (size_t i = 0; i < nodes.size(); ++i) {
    if (i == anchorIdx || !visited[i])
      continue;
    if (Transform3D *st = scene_.Get<Transform3D>(nodes[i].e)) {
      st->position = Vector3Add(st->position, delta);
    }
  }
}

// ------------------------------------------------------------------ viewport

Vector3 EditorApp::CameraForward() const {
  const float cp = std::cos(pitch_);
  return Vector3{cp * std::cos(yaw_), std::sin(pitch_), cp * std::sin(yaw_)};
}

void EditorApp::UpdateCamera(engine::EngineContext &ctx, float dt) {
  ImGuiIO &io = ImGui::GetIO();
  const bool rmb = IsMouseButtonDown(MOUSE_BUTTON_RIGHT);

  if (!vpLooking_ && rmb && vpHovered_) {
    vpLooking_ = true;
    gizmo_.Cancel();
    ctx.window.SetCursorLocked(true);
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
  } else if (vpLooking_ && !rmb) {
    vpLooking_ = false;
    ctx.window.SetCursorLocked(false);
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
  }

  const Vector3 fwd = CameraForward();
  if (vpLooking_) {
    const Vector2 d = GetMouseDelta();
    if (d.x != 0.0f || d.y != 0.0f) {
      yaw_ += d.x * 0.0025f;
      pitch_ = Clamp(pitch_ - d.y * 0.0025f, -1.5f, 1.5f);
      viewportDirty_ = true;
    }
    const Vector3 right =
        Vector3Normalize(Vector3CrossProduct(fwd, Vector3{0, 1, 0}));
    Vector3 move{};
    if (IsKeyDown(KEY_W))
      move = Vector3Add(move, fwd);
    if (IsKeyDown(KEY_S))
      move = Vector3Subtract(move, fwd);
    if (IsKeyDown(KEY_D))
      move = Vector3Add(move, right);
    if (IsKeyDown(KEY_A))
      move = Vector3Subtract(move, right);
    if (IsKeyDown(KEY_E))
      move.y += 1.0f;
    if (IsKeyDown(KEY_Q))
      move.y -= 1.0f;
    if (Vector3LengthSqr(move) > 0.0f) {
      const float speed =
          moveSpeed_ * (IsKeyDown(KEY_LEFT_SHIFT) ? 3.0f : 1.0f);
      camPos_ =
          Vector3Add(camPos_, Vector3Scale(Vector3Normalize(move), speed * dt));
      viewportDirty_ = true;
    }
  } else if (vpHovered_) {
    const float wheel = GetMouseWheelMove();
    if (wheel != 0.0f) {
      camPos_ = Vector3Add(camPos_, Vector3Scale(fwd, wheel * 1.5f));
      viewportDirty_ = true;
    }
  }

  camera_.position = camPos_;
  camera_.target = Vector3Add(camPos_, fwd);
}

void EditorApp::EnsureViewportSize(int w, int h) {
  if (w < 16 || h < 16)
    return;
  if (viewportRt_.id != 0 && w == vpW_ && h == vpH_)
    return;
  if (viewportRt_.id != 0)
    UnloadRenderTexture(viewportRt_);
  viewportRt_ = LoadRenderTexture(w, h);
  SetTextureFilter(viewportRt_.texture, TEXTURE_FILTER_BILINEAR);
  vpW_ = w;
  vpH_ = h;
  viewportDirty_ = true;
}

bool EditorApp::TryResolveMainGameCamera(Camera3D &outCam, float &outNear,
                                         float &outFar,
                                         std::string *outName) {
  Entity found{};
  const engine::CameraComponent *foundComp = nullptr;
  scene_.ForEach<engine::CameraComponent>(
      [&](Entity e, const engine::CameraComponent &cc) {
        if (!found.IsValid() && cc.isMain) {
          found = e;
          foundComp = &cc;
        }
      });
  if (!found.IsValid() || !foundComp)
    return false;

  const Matrix w = ResolveEntityWorldMatrix(found);
  const Vector3 pos{w.m12, w.m13, w.m14};
  // Frente local = +Z (consistente com modelos glTF)
  Vector3 fwd{w.m8, w.m9, w.m10};
  if (Vector3LengthSqr(fwd) > 1e-6f)
    fwd = Vector3Normalize(fwd);
  else
    fwd = {0.0f, 0.0f, 1.0f};

  Vector3 up{w.m4, w.m5, w.m6};
  if (Vector3LengthSqr(up) > 1e-6f)
    up = Vector3Normalize(up);
  else
    up = {0.0f, 1.0f, 0.0f};

  outCam.position = pos;
  outCam.target = Vector3Add(pos, fwd);
  outCam.up = up;
  outCam.fovy = std::clamp(foundComp->fovy, 15.0f, 130.0f);
  outCam.projection = CAMERA_PERSPECTIVE;
  outNear = std::max(0.01f, foundComp->nearClip);
  outFar = std::max(outNear + 1.0f, foundComp->farClip);
  if (outName)
    *outName = scene_.Name(found);
  return true;
}

void EditorApp::RenderViewportTexture(engine::EngineContext &ctx) {
  engine::RenderingServer &r = ctx.renderer;
  r.Debug().SetEnabled(true);

  Camera3D activeCam = camera_;
  float nearClip = 0.05f;
  float farClip = 300.0f;
  const bool usingGameCam =
      (mode_ == EditorMode::Playing && useGameCameraInPlay_ &&
       TryResolveMainGameCamera(activeCam, nearClip, farClip));
  (void)nearClip;
  (void)farClip;

  // Coleta luzes dinâmicas da Scene (1 Direcional + até 8 Point Lights)
  bool hasDirLight = false;
  engine::PointLightData ptLights[engine::RenderingServer::kMaxPointLights];
  int ptCount = 0;
  scene_.ForEach<engine::LightComponent>(
      [&](Entity e, const engine::LightComponent &lc) {
        if (!lc.enabled)
          return;
        const Matrix w = ResolveEntityWorldMatrix(e);
        const auto lt = static_cast<engine::LightType>(lc.type);
        if (lt == engine::LightType::Directional && !hasDirLight) {
          // Direção para a fonte de luz = -frente (+Z) da entidade
          Vector3 dir{-w.m8, -w.m9, -w.m10};
          if (Vector3LengthSqr(dir) < 1e-6f)
            dir = {0.52f, 0.86f, 0.42f};
          r.SetDirectionalLight(
              engine::DirectionalLightData{dir, lc.color, lc.intensity});
          hasDirLight = true;
        } else if (lt == engine::LightType::Point &&
                   ptCount < engine::RenderingServer::kMaxPointLights) {
          ptLights[ptCount++] = engine::PointLightData{
              Vector3{w.m12, w.m13, w.m14}, lc.color, lc.range, lc.intensity};
        }
      });
  if (!hasDirLight)
    r.ResetDefaultLights();
  r.SetPointLights(ptLights, ptCount);

  BeginTextureMode(viewportRt_);
  r.BeginScene(activeCam, kSky, vpW_, vpH_);

  engine::DebugDraw &dd = r.Debug();
  if (showGrid_ && !usingGameCam) {
    constexpr int kHalf = 20;
    for (int i = -kHalf; i <= kHalf; ++i) {
      const Color c =
          (i == 0) ? Color{90, 90, 110, 255} : Color{58, 58, 66, 255};
      dd.Line(Vector3{(float)i, 0, (float)-kHalf},
              Vector3{(float)i, 0, (float)kHalf}, c);
      dd.Line(Vector3{(float)-kHalf, 0, (float)i},
              Vector3{(float)kHalf, 0, (float)i}, c);
    }
  }

  scene_.ForEach<Transform3D>([&](Entity e, Transform3D &) {
    const SkinnedMeshRenderer *smr = scene_.Get<SkinnedMeshRenderer>(e);
    const MeshRenderer *mr = scene_.Get<MeshRenderer>(e);

    AssetGuid modelGuid{};
    Color tint = WHITE;
    bool visible = true;
    bool isSkinned = false;

    if (smr) {
      modelGuid = smr->model;
      tint = smr->tint;
      visible = smr->visible;
      isSkinned = true;
    } else if (mr) {
      modelGuid = mr->model;
      tint = mr->tint;
      visible = mr->visible;
    }
    if (!visible)
      return;

    const ModelInfo *mi = GetModelInfo(modelGuid);
    const Matrix world = ResolveEntityWorldMatrix(e);
    Vector3 pos, axis, scale;
    float angleDeg = 0.0f;
    DecomposeWorldMatrix(world, pos, axis, angleDeg, scale);

    if (mi) {
      // Aplica pose de animação em SkinnedMeshRenderer (próprio ou
      // compartilhado via skeletonSource)
      if (isSkinned) {
        Entity animEntity = (smr->skeletonSource.IsValid() &&
                             scene_.IsAlive(smr->skeletonSource))
                                ? smr->skeletonSource
                                : e;
        if (const Animator *anim = scene_.Get<Animator>(animEntity)) {
          const AssetGuid setGuid = ResolveAnimSetGuid(animEntity, *anim);
          if (const AnimSetCache *set = GetOrLoadAnimSet(setGuid)) {
            if (const ModelAnimation *srcClip =
                    FindClipInSet(*set, anim->currentClip)) {
              if (Model *model = ctx.assets.GetModel(mi->handle)) {
                const std::string resolvedName = anim->currentClip.empty()
                                                     ? set->clipNames[0]
                                                     : anim->currentClip;
                if (const ModelAnimation *remapped = GetOrRemapClip(
                        modelGuid, setGuid, resolvedName, *model, *srcClip)) {
                  const int frame = ComputeAnimFrame(*anim, *remapped);
                  engine::RenderingServer::UpdateSkinnedModel(*model, *remapped,
                                                              frame);
                }
              }
            }
          }
        }
      }

      engine::StaticMeshCmd cmd;
      cmd.model = mi->handle;
      cmd.position = pos;
      cmd.rotationAxis = axis;
      cmd.rotationDeg = angleDeg;
      cmd.scale = scale;
      cmd.tint = tint;
      cmd.surfaceOffset = isSkinned ? smr->surfaceOffset : 0.0f;
      cmd.hiddenMeshMask =
          isSkinned ? static_cast<uint32_t>(smr->hiddenMeshMask) : 0u;
      if (isSkinned && smr->autoMaskCovered) {
        if (const Model *baseModel = ctx.assets.GetModel(mi->handle)) {
          cmd.occlusionMask =
              GetOrBuildOcclusionMask(e, modelGuid, *baseModel);
        }
      }
      const float maxScale = std::max(
          {std::fabs(scale.x), std::fabs(scale.y), std::fabs(scale.z)});
      cmd.cullRadius = mi->pivotRadius * maxScale;
      cmd.maxDrawDist = std::numeric_limits<float>::max();
      r.SubmitStaticMesh(cmd);
    } else {
      const BoundingBox unit{Vector3{-0.25f, -0.25f, -0.25f},
                             Vector3{0.25f, 0.25f, 0.25f}};
      DrawOrientedBoxWires(dd, unit, world, Color{150, 150, 160, 255});
    }
  });

  // Visualização wireframe de Colliders (verde=collider, vermelho=hitbox,
  // azul=hurtbox), CharacterControllers (ciano), Câmeras e Luzes via DebugDraw.
  if (showColliders_ && !usingGameCam) {
    DrawPhysicsDebugShapes(dd);
  }

  // Destaque OBB da selecionada + Gizmo 3D (somente no modo edição)
  if (!usingGameCam && selected_.IsValid() && scene_.IsAlive(selected_)) {
    if (scene_.Get<Transform3D>(selected_)) {
      const Matrix world = ResolveEntityWorldMatrix(selected_);
      const ModelInfo *mi = GetModelInfo(EntityRenderModelGuid(selected_));
      const BoundingBox bb = mi ? mi->bounds
                                : BoundingBox{Vector3{-0.28f, -0.28f, -0.28f},
                                              Vector3{0.28f, 0.28f, 0.28f}};
      DrawOrientedBoxWires(dd, bb, world, Color{255, 210, 60, 255});

      if (mode_ == EditorMode::Editing) {
        gizmo_.Draw(dd, camera_, Vector3{world.m12, world.m13, world.m14});
      }
    }
  }

  r.ExecuteScenePasses();

  // UI In-Game (HUD) — renderizada em 2D dentro do Viewport, 100% separada do
  // ImGui do Editor.
  engine::HudRenderer::Render(scene_, vpW_, vpH_);

  EndTextureMode();
}

void EditorApp::PickAt(float localX, float localY) {
  const Ray worldRay =
      GetScreenToWorldRayEx(Vector2{localX, localY}, camera_, vpW_, vpH_);
  Entity best{};
  float bestDist = std::numeric_limits<float>::max();

  scene_.ForEach<Transform3D>([&](Entity e, Transform3D &) {
    if (const SkinnedMeshRenderer *smr = scene_.Get<SkinnedMeshRenderer>(e);
        smr && !smr->visible)
      return;
    if (const MeshRenderer *mr = scene_.Get<MeshRenderer>(e);
        mr && !mr->visible)
      return;

    const ModelInfo *mi = GetModelInfo(EntityRenderModelGuid(e));
    const BoundingBox localBox =
        mi ? mi->bounds
           : BoundingBox{Vector3{-0.25f, -0.25f, -0.25f},
                         Vector3{0.25f, 0.25f, 0.25f}};

    const Matrix world = ResolveEntityWorldMatrix(e);
    const Matrix inv = MatrixInvert(world);
    Ray localRay;
    localRay.position = Vector3Transform(worldRay.position, inv);
    const Vector3 worldTip = Vector3Add(worldRay.position, worldRay.direction);
    localRay.direction = Vector3Normalize(
        Vector3Subtract(Vector3Transform(worldTip, inv), localRay.position));

    const RayCollision c = GetRayCollisionBox(localRay, localBox);
    if (c.hit) {
      const Vector3 worldHit = Vector3Transform(c.point, world);
      const float worldDist = Vector3Distance(worldRay.position, worldHit);
      if (worldDist < bestDist) {
        bestDist = worldDist;
        best = e;
      }
    }
  });

  selected_ = best;
  viewportDirty_ = true;
}

} // namespace editor