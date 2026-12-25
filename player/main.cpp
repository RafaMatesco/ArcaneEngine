#include "engine/assets/asset_database.h"
#include "engine/assets/project_config.h"
#include "engine/core/engine_loop.h"
#include "engine/core/game_app.h"
#include "engine/platform/crash_log.h"
#include "engine/scene/behavior.h"
#include "engine/scene/components.h"
#include "engine/scene/scene_serializer.h"
#include "engine/ui/hud_renderer.h"

#include "raymath.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

using engine::Animator;
using engine::AssetGuid;
using engine::BoneAttachment;
using engine::CameraComponent;
using engine::Entity;
using engine::LightComponent;
using engine::MeshRenderer;
using engine::SkinnedMeshRenderer;
using engine::Transform3D;

constexpr float kAnimFps = 30.0f;
constexpr Color kSky{130, 178, 224, 255};

std::string LowerExt(const std::string &relPath) {
  std::string e = fs::path(relPath).extension().string();
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return e;
}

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
    outAxis = {0.0f, 1.0f, 0.0f};
    outAngleDeg = 0.0f;
  } else {
    outAngleDeg = angleRad * RAD2DEG;
  }
}

class StandalonePlayerApp final : public engine::IGameApp {
public:
  StandalonePlayerApp(fs::path projectDir, engine::ProjectConfig cfg)
      : projectDir_(std::move(projectDir)),
        assetsRoot_(projectDir_ / "assets"), cfg_(std::move(cfg)) {}

  bool OnInit(engine::EngineContext &ctx) override {
    ctx_ = &ctx;
    engine::RegisterBuiltinComponents(types_);

    if (!cfg_.collisionLayersPath.empty()) {
      ctx.physics.Layers().Load(projectDir_ / cfg_.collisionLayersPath);
    }

    db_ = engine::AssetDatabase::Build(assetsRoot_);

    const fs::path sceneFile = assetsRoot_ / cfg_.initialScene;
    engine::SceneLoadResult res =
        engine::SceneSerializer::Load(scene_, types_, sceneFile);
    if (!res.ok) {
      std::fprintf(stderr, "[arcane_player] Falha ao carregar cena '%s': %s\n",
                   sceneFile.string().c_str(), res.error.c_str());
      return false;
    }

    LoadSceneModels();
    behaviors_.Sync(scene_, behaviorRegistry_, &ctx);
    return true;
  }

  void ProcessInput(engine::EngineContext &ctx, float) override {
    if (IsKeyPressed(KEY_ESCAPE)) {
      ctx.RequestQuit();
    }
  }

  void FixedUpdate(engine::EngineContext &ctx, float fixedDt) override {
    behaviors_.Sync(scene_, behaviorRegistry_, &ctx);
    behaviors_.FixedUpdate(scene_, &ctx, fixedDt);
    ctx.physics.SyncAndStep(
        scene_, fixedDt, ctx.events,
        [this](Entity e) { return ResolveEntityWorldMatrix(e); },
        [this, &ctx](AssetGuid guid) -> const Model * {
          auto it = models_.find(guid.value);
          return (it != models_.end() && it->second.valid)
                     ? ctx.assets.GetModel(it->second.handle)
                     : nullptr;
        });
  }

  void Update(engine::EngineContext &ctx, float dt) override {
    UpdateAnimators(dt);
    behaviors_.Update(scene_, &ctx, dt);

    const Camera3D cam = ResolveActiveCamera();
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
        cam.position);
  }

  void Render(engine::EngineContext &ctx, float) override {
    engine::RenderingServer &r = ctx.renderer;
    const Camera3D cam = ResolveActiveCamera();

    // Iluminação dinâmica
    bool hasDir = false;
    engine::PointLightData pts[engine::RenderingServer::kMaxPointLights];
    int ptCount = 0;
    scene_.ForEach<LightComponent>([&](Entity e, const LightComponent &lc) {
      if (!lc.enabled)
        return;
      const Matrix w = ResolveEntityWorldMatrix(e);
      if (static_cast<engine::LightType>(lc.type) ==
              engine::LightType::Directional &&
          !hasDir) {
        Vector3 dir{-w.m8, -w.m9, -w.m10};
        if (Vector3LengthSqr(dir) < 1e-6f)
          dir = {0.52f, 0.86f, 0.42f};
        r.SetDirectionalLight(
            engine::DirectionalLightData{dir, lc.color, lc.intensity});
        hasDir = true;
      } else if (static_cast<engine::LightType>(lc.type) ==
                     engine::LightType::Point &&
                 ptCount < engine::RenderingServer::kMaxPointLights) {
        pts[ptCount++] = engine::PointLightData{
            Vector3{w.m12, w.m13, w.m14}, lc.color, lc.range, lc.intensity};
      }
    });
    if (!hasDir)
      r.ResetDefaultLights();
    r.SetPointLights(pts, ptCount);

    const int sw = GetScreenWidth();
    const int sh = GetScreenHeight();
    r.BeginScene(cam, kSky, sw, sh);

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
      if (!visible || !modelGuid.IsValid())
        return;

      auto mit = models_.find(modelGuid.value);
      if (mit == models_.end() || !mit->second.valid)
        return;
      const ModelEntry &mi = mit->second;

      const Matrix world = ResolveEntityWorldMatrix(e);
      Vector3 pos, axis, scale;
      float angleDeg = 0.0f;
      DecomposeWorldMatrix(world, pos, axis, angleDeg, scale);

      if (isSkinned) {
        Entity animEntity = (smr->skeletonSource.IsValid() &&
                             scene_.IsAlive(smr->skeletonSource))
                                ? smr->skeletonSource
                                : e;
        if (const Animator *anim = scene_.Get<Animator>(animEntity)) {
          const AssetGuid setGuid = ResolveAnimSetGuid(animEntity, *anim);
          if (const AnimSet *set = GetOrLoadAnimSet(setGuid)) {
            if (const ModelAnimation *srcClip =
                    FindClipInSet(*set, anim->currentClip)) {
              if (Model *model = ctx.assets.GetModel(mi.handle)) {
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
      cmd.model = mi.handle;
      cmd.position = pos;
      cmd.rotationAxis = axis;
      cmd.rotationDeg = angleDeg;
      cmd.scale = scale;
      cmd.tint = tint;
      cmd.surfaceOffset = isSkinned ? smr->surfaceOffset : 0.0f;
      cmd.hiddenMeshMask =
          isSkinned ? static_cast<uint32_t>(smr->hiddenMeshMask) : 0u;
      if (isSkinned && smr->autoMaskCovered) {
        if (const Model *baseModel = ctx.assets.GetModel(mi.handle)) {
          cmd.occlusionMask =
              GetOrBuildOcclusionMask(e, modelGuid, *baseModel);
        }
      }
      const float maxScale = std::max(
          {std::fabs(scale.x), std::fabs(scale.y), std::fabs(scale.z)});
      cmd.cullRadius = mi.pivotRadius * maxScale;
      cmd.maxDrawDist = std::numeric_limits<float>::max();
      r.SubmitStaticMesh(cmd);
    });

    r.ExecuteScenePasses();
    engine::HudRenderer::Render(scene_, sw, sh);
  }

  void OnShutdown(engine::EngineContext &ctx) override {
    behaviors_.Clear(scene_);
    ctx.audio.StopSceneAudio();
    for (auto &[_, m] : occlusionMasks_) {
      engine::RenderingServer::UnloadOcclusionMaskGPU(m);
    }
    occlusionMasks_.clear();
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
    for (auto &[_, mi] : models_) {
      if (mi.handle.IsValid())
        ctx.assets.Release(mi.handle);
    }
    models_.clear();
  }

private:
  struct ModelEntry {
    engine::ModelHandle handle{};
    float pivotRadius = 2.0f;
    bool valid = false;
  };
  struct AnimSet {
    ModelAnimation *anims = nullptr;
    int count = 0;
    std::vector<std::string> clipNames;
    bool valid = false;
  };
  struct RemappedClip {
    ModelAnimation anim{};
    bool valid = false;
  };

  void LoadSceneModels() {
    auto loadGuid = [&](AssetGuid guid) {
      if (!guid.IsValid() || models_.count(guid.value) != 0)
        return;
      const auto *entry = db_.Find(guid);
      if (!entry)
        return;
      ModelEntry me;
      const std::string abs = (assetsRoot_ / entry->relPath).string();
      me.handle = ctx_->renderer.LoadStaticModel(abs.c_str());
      if (Model *m = ctx_->assets.GetModel(me.handle)) {
        const BoundingBox bb = GetModelBoundingBox(*m);
        const float mx = std::max(std::fabs(bb.min.x), std::fabs(bb.max.x));
        const float my = std::max(std::fabs(bb.min.y), std::fabs(bb.max.y));
        const float mz = std::max(std::fabs(bb.min.z), std::fabs(bb.max.z));
        me.pivotRadius = std::sqrt(mx * mx + my * my + mz * mz);
        me.valid = true;
      }
      models_[guid.value] = me;
    };
    scene_.ForEach<MeshRenderer>(
        [&](Entity, const MeshRenderer &mr) { loadGuid(mr.model); });
    scene_.ForEach<SkinnedMeshRenderer>(
        [&](Entity, const SkinnedMeshRenderer &smr) { loadGuid(smr.model); });
  }

  AssetGuid ResolveAnimSetGuid(Entity e, const Animator &anim) const {
    if (anim.animationSet.IsValid())
      return anim.animationSet;
    if (const SkinnedMeshRenderer *smr = scene_.Get<SkinnedMeshRenderer>(e);
        smr && smr->model.IsValid())
      return smr->model;
    return AssetGuid{};
  }

  const AnimSet *GetOrLoadAnimSet(AssetGuid guid) {
    if (!guid.IsValid())
      return nullptr;
    auto it = animSets_.find(guid.value);
    if (it != animSets_.end())
      return it->second.valid ? &it->second : nullptr;

    AnimSet as;
    if (const auto *entry = db_.Find(guid)) {
      const std::string ext = LowerExt(entry->relPath);
      if (ext == ".glb" || ext == ".gltf" || ext == ".iqm") {
        const std::string abs = (assetsRoot_ / entry->relPath).string();
        int count = 0;
        ModelAnimation *anims = LoadModelAnimations(abs.c_str(), &count);
        if (anims && count > 0) {
          as.anims = anims;
          as.count = count;
          for (int i = 0; i < count; ++i) {
            as.clipNames.emplace_back(anims[i].name[0]
                                          ? anims[i].name
                                          : ("Clip " + std::to_string(i)));
          }
          as.valid = true;
        }
      }
    }
    auto [ins, _] = animSets_.emplace(guid.value, std::move(as));
    return ins->second.valid ? &ins->second : nullptr;
  }

  const ModelAnimation *FindClipInSet(const AnimSet &set,
                                      const std::string &name) const {
    if (!set.valid || !set.anims || set.count <= 0)
      return nullptr;
    if (!name.empty()) {
      for (int i = 0; i < set.count; ++i) {
        if (set.clipNames[static_cast<size_t>(i)] == name)
          return &set.anims[i];
      }
    }
    return &set.anims[0];
  }

  const ModelAnimation *GetOrRemapClip(AssetGuid modelGuid, AssetGuid setGuid,
                                       const std::string &clipName,
                                       const Model &model,
                                       const ModelAnimation &src) {
    const std::string key =
        modelGuid.ToString() + ":" + setGuid.ToString() + ":" + clipName;
    auto it = remappedClips_.find(key);
    if (it != remappedClips_.end())
      return it->second.valid ? &it->second.anim : nullptr;

    RemappedClip rc;
    rc.valid =
        engine::RenderingServer::RemapAnimationToModel(model, src, rc.anim);
    auto [ins, _] = remappedClips_.emplace(key, std::move(rc));
    return ins->second.valid ? &ins->second.anim : nullptr;
  }

  int ComputeAnimFrame(const Animator &anim, const ModelAnimation &clip) const {
    if (clip.frameCount <= 1)
      return 0;
    const float raw = anim.timeSec * kAnimFps;
    if (anim.loop) {
      int f = static_cast<int>(std::floor(raw)) % clip.frameCount;
      if (f < 0)
        f += clip.frameCount;
      return f;
    }
    return std::clamp(static_cast<int>(std::floor(raw)), 0,
                      clip.frameCount - 1);
  }

  void UpdateAnimators(float dt) {
    scene_.ForEach<Animator>([&](Entity e, Animator &anim) {
      if (!anim.playing || std::fabs(anim.speed) < 1e-5f)
        return;
      const AssetGuid setGuid = ResolveAnimSetGuid(e, anim);
      const AnimSet *set = GetOrLoadAnimSet(setGuid);
      if (!set)
        return;
      const ModelAnimation *clip = FindClipInSet(*set, anim.currentClip);
      if (!clip || clip->frameCount <= 1)
        return;
      const float dur = static_cast<float>(clip->frameCount - 1) / kAnimFps;
      anim.timeSec += dt * anim.speed;
      if (anim.loop && dur > 1e-4f) {
        anim.timeSec = std::fmod(anim.timeSec, dur);
        if (anim.timeSec < 0.0f)
          anim.timeSec += dur;
      } else {
        anim.timeSec = std::clamp(anim.timeSec, 0.0f, dur);
      }
    });
  }

  bool TryGetEntityBoneMatrix(Entity target, const std::string &boneName,
                              Matrix &outBoneLocal) {
    if (!target.IsValid() || !scene_.IsAlive(target) || boneName.empty())
      return false;
    AssetGuid modelGuid{};
    if (const SkinnedMeshRenderer *smr = scene_.Get<SkinnedMeshRenderer>(target))
      modelGuid = smr->model;
    auto mit = models_.find(modelGuid.value);
    if (mit == models_.end() || !mit->second.valid)
      return false;
    Model *model = ctx_->assets.GetModel(mit->second.handle);
    if (!model || !model->bones || model->boneCount <= 0)
      return false;

    int boneIdx = -1;
    for (int i = 0; i < model->boneCount; ++i) {
      const std::string bn = model->bones[i].name[0]
                                 ? model->bones[i].name
                                 : ("Bone_" + std::to_string(i));
      if (bn == boneName) {
        boneIdx = i;
        break;
      }
    }
    if (boneIdx < 0)
      return false;

    Transform bt{{0, 0, 0}, QuaternionIdentity(), {1, 1, 1}};
    bool gotPose = false;
    Entity animEntity = target;
    if (const SkinnedMeshRenderer *smr =
            scene_.Get<SkinnedMeshRenderer>(target)) {
      if (smr->skeletonSource.IsValid() && scene_.IsAlive(smr->skeletonSource))
        animEntity = smr->skeletonSource;
    }
    if (const Animator *anim = scene_.Get<Animator>(animEntity)) {
      const AssetGuid setGuid = ResolveAnimSetGuid(animEntity, *anim);
      if (const AnimSet *set = GetOrLoadAnimSet(setGuid)) {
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
    if (!gotPose && model->bindPose)
      bt = model->bindPose[boneIdx];

    outBoneLocal = MatrixMultiply(
        MatrixMultiply(MatrixScale(bt.scale.x, bt.scale.y, bt.scale.z),
                       QuaternionToMatrix(bt.rotation)),
        MatrixTranslate(bt.translation.x, bt.translation.y, bt.translation.z));
    return true;
  }

  Matrix ResolveEntityWorldMatrix(Entity e, int depth = 0) {
    if (depth > 16 || !e.IsValid() || !scene_.IsAlive(e))
      return MatrixIdentity();
    if (const BoneAttachment *ba = scene_.Get<BoneAttachment>(e)) {
      Matrix boneLocal = MatrixIdentity();
      if (TryGetEntityBoneMatrix(ba->targetEntity, ba->boneName, boneLocal)) {
        const Transform3D off{ba->offsetPos, ba->offsetRotDeg, ba->offsetScale};
        return MatrixMultiply(
            MatrixMultiply(engine::LocalMatrix(off), boneLocal),
            ResolveEntityWorldMatrix(ba->targetEntity, depth + 1));
      }
    }
    const Transform3D *t = scene_.Get<Transform3D>(e);
    Matrix local = t ? engine::LocalMatrix(*t) : MatrixIdentity();
    const Entity parent = scene_.Parent(e);
    return parent.IsValid()
               ? MatrixMultiply(local,
                                ResolveEntityWorldMatrix(parent, depth + 1))
               : local;
  }

  const engine::ModelOcclusionMask *
  GetOrBuildOcclusionMask(Entity baseEntity, AssetGuid baseModelGuid,
                          const Model &baseModel) {
    constexpr size_t kMaxOcc = 16;
    engine::OccluderInput inputs[kMaxOcc];
    uint64_t guids[kMaxOcc];
    uint32_t masks[kMaxOcc];
    size_t cnt = 0;

    scene_.ForEach<SkinnedMeshRenderer>(
        [&](Entity other, const SkinnedMeshRenderer &osmr) {
          if (cnt >= kMaxOcc || other == baseEntity || !osmr.visible ||
              !osmr.model.IsValid() || !(osmr.skeletonSource == baseEntity))
            return;
          auto it = models_.find(osmr.model.value);
          if (it == models_.end() || !it->second.valid)
            return;
          const Model *om = ctx_->assets.GetModel(it->second.handle);
          if (!om)
            return;
          inputs[cnt] = {om, static_cast<uint32_t>(osmr.hiddenMeshMask)};
          guids[cnt] = osmr.model.value;
          masks[cnt] = static_cast<uint32_t>(osmr.hiddenMeshMask);
          ++cnt;
        });
    if (cnt == 0)
      return nullptr;

    uint64_t key = 14695981039346656037ull;
    auto mix = [&key](uint64_t v) {
      key ^= v;
      key *= 1099511628211ull;
    };
    mix(baseModelGuid.value);
    mix(static_cast<uint64_t>(cnt));
    for (size_t i = 0; i < cnt; ++i) {
      mix(guids[i]);
      mix(masks[i]);
    }
    auto it = occlusionMasks_.find(key);
    if (it != occlusionMasks_.end())
      return it->second.IsActive() ? &it->second : nullptr;

    auto [ins, _] = occlusionMasks_.emplace(
        key, engine::RenderingServer::BuildOcclusionMaskGPU(baseModel, inputs,
                                                            cnt));
    return ins->second.IsActive() ? &ins->second : nullptr;
  }

  Camera3D ResolveActiveCamera() {
    Entity found{};
    const CameraComponent *foundComp = nullptr;
    scene_.ForEach<CameraComponent>(
        [&](Entity e, const CameraComponent &cc) {
          if (!found.IsValid() && cc.isMain) {
            found = e;
            foundComp = &cc;
          }
        });
    if (found.IsValid() && foundComp) {
      const Matrix w = ResolveEntityWorldMatrix(found);
      const Vector3 pos{w.m12, w.m13, w.m14};
      Vector3 fwd{w.m8, w.m9, w.m10};
      fwd = (Vector3LengthSqr(fwd) > 1e-6f) ? Vector3Normalize(fwd)
                                            : Vector3{0, 0, 1};
      Vector3 up{w.m4, w.m5, w.m6};
      up = (Vector3LengthSqr(up) > 1e-6f) ? Vector3Normalize(up)
                                          : Vector3{0, 1, 0};
      return Camera3D{pos, Vector3Add(pos, fwd), up,
                      std::clamp(foundComp->fovy, 15.0f, 130.0f),
                      CAMERA_PERSPECTIVE};
    }
    return Camera3D{{0.0f, 2.2f, 4.5f},
                    {0.0f, 1.0f, 0.0f},
                    {0.0f, 1.0f, 0.0f},
                    60.0f,
                    CAMERA_PERSPECTIVE};
  }

  fs::path projectDir_;
  fs::path assetsRoot_;
  engine::ProjectConfig cfg_;
  engine::EngineContext *ctx_ = nullptr;
  engine::TypeRegistry types_;
  engine::AssetDatabase db_;
  engine::Scene scene_;
  engine::BehaviorRegistry behaviorRegistry_;
  engine::BehaviorRunner behaviors_;
  std::unordered_map<uint64_t, ModelEntry> models_;
  std::unordered_map<uint64_t, AnimSet> animSets_;
  std::unordered_map<std::string, RemappedClip> remappedClips_;
  std::unordered_map<uint64_t, engine::ModelOcclusionMask> occlusionMasks_;
};

} // namespace

int main(int argc, char **argv) {
  fs::path projectDir = fs::current_path();
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::string(argv[i]) == "--project") {
      projectDir = fs::path(argv[i + 1]);
    }
  }
  if (!fs::exists(projectDir / "project.json") &&
      !fs::exists(projectDir / "assets")) {
    // Tenta subir até 3 níveis (útil quando rodado de build/player/Release)
    fs::path probe = projectDir;
    for (int up = 0; up < 4; ++up) {
      if (fs::exists(probe / "project.json") || fs::exists(probe / "assets")) {
        projectDir = probe;
        break;
      }
      if (!probe.has_parent_path())
        break;
      probe = probe.parent_path();
    }
  }

  engine::ProjectConfig cfg;
  cfg.Load(projectDir / "project.json");

  engine::LoopConfig loopCfg;
  loopCfg.window.width = cfg.windowWidth;
  loopCfg.window.height = cfg.windowHeight;
  loopCfg.window.title = cfg.windowTitle.c_str();
  loopCfg.window.resizable = true;

  StandalonePlayerApp app(projectDir, cfg);
  engine::EngineLoop loop;
  return loop.Run(app, loopCfg);
}
