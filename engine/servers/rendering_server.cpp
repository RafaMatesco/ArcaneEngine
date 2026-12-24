#include "rendering_server.h"
#include "raymath.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace engine {

namespace {

bool EqualsIgnoreCase(const char *a, const char *b) {
  if (!a || !b)
    return false;
  while (*a && *b) {
    if (std::tolower(static_cast<unsigned char>(*a)) !=
        std::tolower(static_cast<unsigned char>(*b))) {
      return false;
    }
    ++a;
    ++b;
  }
  return *a == *b;
}

const ModelAnimation *FindAnimByName(const ModelAnimation *anims, int count,
                                     const char *name) {
  if (!anims || count <= 0 || !name)
    return nullptr;
  for (int i = 0; i < count; ++i) {
    if (std::strcmp(anims[i].name, name) == 0) {
      return &anims[i];
    }
  }
  return nullptr;
}

constexpr const char *kToonVertexShader = R"(
#version 330

in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;
uniform float surfaceOffset;

out vec3 fragPosition;
out vec2 fragTexCoord;
out vec3 fragNormal;
out vec4 fragColor;

void main() {
    float nLen = length(vertexNormal);
    vec3 displacedPos = vertexPosition + ((nLen > 0.0001) ? (vertexNormal / nLen) * surfaceOffset : vec3(0.0));
    vec4 worldPos = matModel * vec4(displacedPos, 1.0);
    fragPosition = worldPos.xyz;
    fragTexCoord = vertexTexCoord;
    fragNormal = normalize(vec3(matNormal * vec4(vertexNormal, 0.0)));
    fragColor = vertexColor;
    gl_Position = mvp * vec4(displacedPos, 1.0);
}
)";

constexpr const char *kToonFragmentShader = R"(
#version 330

in vec3 fragPosition;
in vec2 fragTexCoord;
in vec3 fragNormal;
in vec4 fragColor;

uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 viewPos;
uniform vec3 lightDir;
uniform int ignoreVertexColor;

out vec4 finalColor;

void main() {
    vec4 texelColor = texture(texture0, fragTexCoord);
    float alpha = texelColor.a * colDiffuse.a;
    if (ignoreVertexColor == 0) {
        alpha *= fragColor.a;
    }
    if (alpha < 0.35) {
        discard;
    }

    vec3 N = normalize(fragNormal);
    vec3 L = normalize(lightDir);
    vec3 V = normalize(viewPos - fragPosition);

    float ndl = dot(N, L) * 0.5 + 0.5;
    float bandLow  = smoothstep(0.30, 0.46, ndl);
    float bandHigh = smoothstep(0.68, 0.82, ndl);
    float toon = mix(0.66, 0.88, bandLow);
    toon = mix(toon, 1.08, bandHigh);

    vec3 coolShadow = vec3(0.88, 0.93, 1.00);
    vec3 warmLight  = vec3(1.04, 1.01, 0.96);
    vec3 lightTint  = mix(coolShadow, warmLight, bandLow);

    float rim = 1.0 - max(dot(N, V), 0.0);
    float rimFactor = smoothstep(0.70, 0.93, rim) * 0.12;

    vec3 vCol = (ignoreVertexColor != 0) ? vec3(1.0) : fragColor.rgb;
    vec3 baseColor = texelColor.rgb * vCol * colDiffuse.rgb;
    vec3 color = baseColor * toon * lightTint + vec3(rimFactor);

    float dist = length(viewPos - fragPosition);
    float fogFactor = smoothstep(85.0, 210.0, dist) * 0.55;
    vec3 fogColor = vec3(0.62, 0.78, 0.92);
    color = mix(color, fogColor, fogFactor);

    finalColor = vec4(color, alpha);
}
)";

} // namespace

// ---------------------------------------------------------------- ViewFrustum

ViewFrustum ViewFrustum::FromCamera(const Camera3D &cam, float aspect,
                                    float nearZ, float farZ) {
  ViewFrustum f{};
  f.origin = cam.position;
  Vector3 fwd = Vector3Subtract(cam.target, cam.position);
  if (Vector3LengthSqr(fwd) > 0.00001f) {
    f.forward = Vector3Normalize(fwd);
  }
  Vector3 upRef = (Vector3LengthSqr(cam.up) > 0.00001f)
                      ? Vector3Normalize(cam.up)
                      : Vector3{0.0f, 1.0f, 0.0f};
  Vector3 right = Vector3CrossProduct(f.forward, upRef);
  if (Vector3LengthSqr(right) > 0.00001f) {
    f.right = Vector3Normalize(right);
  }
  f.up = Vector3CrossProduct(f.right, f.forward);

  f.nearPlane = nearZ;
  f.farPlane = farZ;

  const float halfFovY = std::clamp(cam.fovy, 10.0f, 150.0f) * 0.5f * DEG2RAD;
  f.tanHalfFovY = std::tan(halfFovY);
  f.secHalfFovY = 1.0f / std::cos(halfFovY);

  const float safeAspect = (aspect > 0.1f) ? aspect : (16.0f / 9.0f);
  f.tanHalfFovX = f.tanHalfFovY * safeAspect;
  f.secHalfFovX = std::sqrt(1.0f + f.tanHalfFovX * f.tanHalfFovX);
  return f;
}

bool ViewFrustum::ContainsSphere(const Vector3 &center, float radius,
                                 float maxDist) const {
  const Vector3 v = Vector3Subtract(center, origin);
  const float distSq = Vector3LengthSqr(v);
  const float effMax = std::min(farPlane, maxDist) + radius;
  if (distSq > effMax * effMax) {
    return false;
  }

  const float z = Vector3DotProduct(v, forward);
  if (z < nearPlane - radius) {
    return false;
  }

  const float y = std::fabs(Vector3DotProduct(v, up));
  if (y > z * tanHalfFovY + radius * secHalfFovY) {
    return false;
  }

  const float x = std::fabs(Vector3DotProduct(v, right));
  if (x > z * tanHalfFovX + radius * secHalfFovX) {
    return false;
  }

  return true;
}

// ----------------------------------------------------------------
// RenderingServer Lifecycle

void RenderingServer::Init(AssetManager &assets) {
  if (initialized_)
    return;
  assets_ = &assets;

  opaqueQueue_.reserve(1024);
  translucentQueue_.reserve(64);
  skinnedQueue_.reserve(96);
  vfxOrbQueue_.reserve(256);
  vfxParticleQueue_.reserve(512);
  vfxCylinderQueue_.reserve(64);

  toonShaderHandle_ = assets.LoadShaderFromSource(
      "engine_toon", kToonVertexShader, kToonFragmentShader);
  if (Shader *shader = assets.GetShader(toonShaderHandle_)) {
    toonShader_ = *shader;
    viewPosLoc_ = GetShaderLocation(toonShader_, "viewPos");
    lightDirLoc_ = GetShaderLocation(toonShader_, "lightDir");
    ignoreVColLoc_ = GetShaderLocation(toonShader_, "ignoreVertexColor");
    surfaceOffsetLoc_ = GetShaderLocation(toonShader_, "surfaceOffset");

    const Vector3 lightDir = Vector3Normalize(Vector3{0.52f, 0.86f, 0.42f});
    const float lightValues[3] = {lightDir.x, lightDir.y, lightDir.z};
    SetShaderValue(toonShader_, lightDirLoc_, lightValues, SHADER_UNIFORM_VEC3);
    int one = 1;
    SetShaderValue(toonShader_, ignoreVColLoc_, &one, SHADER_UNIFORM_INT);
    float zeroOffset = 0.0f;
    SetShaderValue(toonShader_, surfaceOffsetLoc_, &zeroOffset,
                   SHADER_UNIFORM_FLOAT);
    shaderReady_ = true;
  }

  initialized_ = true;
}

void RenderingServer::Shutdown() {
  if (!initialized_)
    return;

  for (auto &rig : rigs_) {
    if (!rig.alive)
      continue;
    for (size_t i = 0; i < kMaxRigClips; ++i) {
      if (rig.hasClip[i]) {
        UnloadRemappedAnimation(rig.clips[i]);
        rig.hasClip[i] = false;
      }
    }
    if (assets_ && rig.modelHandle.IsValid()) {
      assets_->Release(rig.modelHandle);
    }
    rig.modelHandle = {};
    rig.model = nullptr;
    rig.alive = false;
  }
  rigs_.clear();
  if (++rigGeneration_ == 0)
    rigGeneration_ = 1;

  if (assets_ && shaderReady_) {
    assets_->Release(toonShaderHandle_);
  }
  toonShaderHandle_ = {};
  toonShader_ = {};
  shaderReady_ = false;
  assets_ = nullptr;
  initialized_ = false;
}

// ---------------------------------------------------------------- Resource
// Registration

void RenderingServer::PrepareModelMaterials(ModelHandle handle, Model &m) {
  if (shaderReady_ && assets_) {
    assets_->ApplyShader(handle, toonShaderHandle_);
  }
  for (int i = 0; i < m.materialCount; ++i) {
    Texture2D &tex = m.materials[i].maps[MATERIAL_MAP_DIFFUSE].texture;
    if (tex.id > 0 && tex.mipmaps <= 1 && tex.width >= 16 && tex.height >= 16) {
      GenTextureMipmaps(&tex);
      SetTextureFilter(tex, TEXTURE_FILTER_TRILINEAR);
    }
  }
}

ModelHandle RenderingServer::LoadStaticModel(const char *modelPath) {
  if (!assets_ || !modelPath)
    return {};
  ModelHandle h = assets_->LoadModel(modelPath);
  if (Model *m = assets_->GetModel(h)) {
    PrepareModelMaterials(h, *m);
  }
  return h;
}

bool RenderingServer::RemapAnimationToModel(const Model &model,
                                            const ModelAnimation &src,
                                            ModelAnimation &dst) {
  if (model.boneCount <= 0 || src.boneCount <= 0 || src.frameCount <= 0 ||
      !model.bones || !src.bones || !src.framePoses) {
    return false;
  }

  dst = {};
  dst.boneCount = model.boneCount;
  dst.frameCount = src.frameCount;
  std::strncpy(dst.name, src.name, sizeof(dst.name) - 1);
  dst.bones =
      static_cast<BoneInfo *>(RL_CALLOC(dst.boneCount, sizeof(BoneInfo)));
  dst.framePoses =
      static_cast<Transform **>(RL_CALLOC(dst.frameCount, sizeof(Transform *)));

  std::vector<int> srcIndexForModelBone(model.boneCount, -1);
  for (int i = 0; i < model.boneCount; ++i) {
    dst.bones[i] = model.bones[i];
    for (int j = 0; j < src.boneCount; ++j) {
      if (EqualsIgnoreCase(model.bones[i].name, src.bones[j].name)) {
        srcIndexForModelBone[i] = j;
        break;
      }
    }
  }

  for (int f = 0; f < dst.frameCount; ++f) {
    dst.framePoses[f] =
        static_cast<Transform *>(RL_CALLOC(dst.boneCount, sizeof(Transform)));
    for (int i = 0; i < dst.boneCount; ++i) {
      const int j = srcIndexForModelBone[i];
      if (j >= 0) {
        dst.framePoses[f][i] = src.framePoses[f][j];
      } else if (model.bindPose) {
        dst.framePoses[f][i] = model.bindPose[i];
      } else {
        dst.framePoses[f][i] =
            Transform{{0, 0, 0}, QuaternionIdentity(), {1, 1, 1}};
      }
    }
  }
  return true;
}

void RenderingServer::UnloadRemappedAnimation(ModelAnimation &anim) {
  if (anim.framePoses) {
    for (int f = 0; f < anim.frameCount; ++f) {
      RL_FREE(anim.framePoses[f]);
    }
    RL_FREE(anim.framePoses);
    anim.framePoses = nullptr;
  }
  if (anim.bones) {
    RL_FREE(anim.bones);
    anim.bones = nullptr;
  }
  anim.boneCount = 0;
  anim.frameCount = 0;
}

RigHandle RenderingServer::LoadRig(const RigLoadDesc &desc) {
  if (!assets_ || !desc.modelPath)
    return {};

  ModelHandle mh = assets_->LoadModel(desc.modelPath);
  Model *model = assets_->GetModel(mh);
  if (!model)
    return {};

  SkinnedRigResource rig{};
  rig.modelHandle = mh;
  rig.model = model;
  rig.alive = true;

  if (desc.clipBelowHeight) {
    for (int m = 0; m < model->meshCount; ++m) {
      Mesh &mesh = model->meshes[m];
      if (!mesh.vertices || !mesh.indices || mesh.triangleCount <= 0)
        continue;
      for (int t = 0; t < mesh.triangleCount; ++t) {
        const unsigned short i0 = mesh.indices[t * 3 + 0];
        const unsigned short i1 = mesh.indices[t * 3 + 1];
        const unsigned short i2 = mesh.indices[t * 3 + 2];
        const float y0 = mesh.vertices[i0 * 3 + 1];
        const float y1 = mesh.vertices[i1 * 3 + 1];
        const float y2 = mesh.vertices[i2 * 3 + 1];
        if (y0 < desc.minVertexY || y1 < desc.minVertexY ||
            y2 < desc.minVertexY) {
          mesh.indices[t * 3 + 1] = i0;
          mesh.indices[t * 3 + 2] = i0;
        }
      }
      UpdateMeshBuffer(mesh, 6, mesh.indices,
                       mesh.triangleCount * 3 * sizeof(unsigned short), 0);
    }
  }

  PrepareModelMaterials(mh, *model);

  int primaryCount = 0;
  const ModelAnimation *primaryAnims =
      assets_->GetAnimations(desc.primaryAnimSet, primaryCount);
  int fallbackCount = 0;
  const ModelAnimation *fallbackAnims =
      assets_->GetAnimations(desc.fallbackAnimSet, fallbackCount);

  for (size_t i = 0; i < desc.clipCount; ++i) {
    const RigClipMapping &cm = desc.clips[i];
    if (cm.slot >= kMaxRigClips)
      continue;

    const ModelAnimation *src =
        FindAnimByName(primaryAnims, primaryCount, cm.primaryName);
    if (!src && cm.fallbackName) {
      src = FindAnimByName(fallbackAnims, fallbackCount, cm.fallbackName);
    }
    if (!src && cm.fallbackName) {
      src = FindAnimByName(primaryAnims, primaryCount, cm.fallbackName);
    }
    if (src && RemapAnimationToModel(*model, *src, rig.clips[cm.slot])) {
      rig.hasClip[cm.slot] = true;
    }
  }

  rig.hideIn1P.assign(model->meshCount, false);
  int headBoneIdx = -1;
  int chestBoneIdx = -1;
  rig.handSlotBoneIdx = -1;
  for (int b = 0; b < model->boneCount; ++b) {
    const char *bname = model->bones[b].name;
    if (EqualsIgnoreCase(bname, "Head")) {
      headBoneIdx = b;
    } else if (EqualsIgnoreCase(bname, "spine_03") ||
               EqualsIgnoreCase(bname, "chest")) {
      chestBoneIdx = b;
    } else if (EqualsIgnoreCase(bname, "hand_r") ||
               EqualsIgnoreCase(bname, "handslot.r")) {
      rig.handSlotBoneIdx = b;
    }
  }

  for (int m = 0; m < model->meshCount; ++m) {
    Mesh &mesh = model->meshes[m];
    if (mesh.vertexCount <= 0)
      continue;

    if (!mesh.boneIds || !mesh.boneWeights) {
      const BoundingBox bb = GetMeshBoundingBox(mesh);
      unsigned char attachBone = 0;
      if (bb.min.y > 1.25f && headBoneIdx >= 0) {
        attachBone = static_cast<unsigned char>(headBoneIdx);
      } else if (chestBoneIdx >= 0) {
        attachBone = static_cast<unsigned char>(chestBoneIdx);
      }
      if (!mesh.boneIds) {
        mesh.boneIds = static_cast<unsigned char *>(
            RL_CALLOC(mesh.vertexCount * 4, sizeof(unsigned char)));
        for (int v = 0; v < mesh.vertexCount; ++v)
          mesh.boneIds[v * 4] = attachBone;
      }
      if (!mesh.boneWeights) {
        mesh.boneWeights = static_cast<float *>(
            RL_CALLOC(mesh.vertexCount * 4, sizeof(float)));
        for (int v = 0; v < mesh.vertexCount; ++v)
          mesh.boneWeights[v * 4] = 1.0f;
      }
      if (!mesh.animVertices && mesh.vertices) {
        mesh.animVertices = static_cast<float *>(
            RL_CALLOC(mesh.vertexCount * 3, sizeof(float)));
        std::memcpy(mesh.animVertices, mesh.vertices,
                    mesh.vertexCount * 3 * sizeof(float));
      }
      if (!mesh.animNormals && mesh.normals) {
        mesh.animNormals = static_cast<float *>(
            RL_CALLOC(mesh.vertexCount * 3, sizeof(float)));
        std::memcpy(mesh.animNormals, mesh.normals,
                    mesh.vertexCount * 3 * sizeof(float));
      }
      if (!mesh.boneMatrices && model->boneCount > 0) {
        mesh.boneMatrices =
            static_cast<Matrix *>(RL_CALLOC(model->boneCount, sizeof(Matrix)));
        for (int b = 0; b < model->boneCount; ++b)
          mesh.boneMatrices[b] = MatrixIdentity();
      }
    }

    if (headBoneIdx >= 0 && mesh.boneIds) {
      int headVerts = 0;
      for (int v = 0; v < mesh.vertexCount; ++v) {
        if (mesh.boneIds[v * 4] == headBoneIdx)
          ++headVerts;
      }
      if (headVerts * 2 >= mesh.vertexCount) {
        rig.hideIn1P[m] = true;
      }
    }
  }

  const uint32_t idx = static_cast<uint32_t>(rigs_.size());
  rigs_.push_back(std::move(rig));
  return RigHandle{idx, rigGeneration_};
}

RenderingServer::SkinnedRigResource *RenderingServer::GetRig(RigHandle h) {
  if (!h.IsValid() || h.generation != rigGeneration_ || h.index >= rigs_.size())
    return nullptr;
  SkinnedRigResource &r = rigs_[h.index];
  return (r.alive && r.model) ? &r : nullptr;
}

// ---------------------------------------------------------------- Scene
// Submission & Culling

void RenderingServer::BeginScene(const Camera3D &camera, Color skyClearColor,
                                 int viewportWidth, int viewportHeight) {
  debug_.Clear(); // descarta submissões de frames sem ExecuteScenePasses
  activeCamera_ = camera;
  clearColor_ = skyClearColor;
  const float aspect = (viewportHeight > 0)
                           ? (static_cast<float>(viewportWidth) /
                              static_cast<float>(viewportHeight))
                           : (16.0f / 9.0f);
  frustum_ = ViewFrustum::FromCamera(camera, aspect, 0.05f, 280.0f);

  opaqueQueue_.clear();
  translucentQueue_.clear();
  skinnedQueue_.clear();
  vfxOrbQueue_.clear();
  vfxParticleQueue_.clear();
  vfxCylinderQueue_.clear();
  currentStats_ = RenderStats{};

  for (auto &rig : rigs_) {
    rig.lastAnimatedClip = 0xFFFFFFFFu;
    rig.lastAnimatedFrame = -1;
  }
}

void RenderingServer::SubmitStaticMesh(const StaticMeshCmd &cmd) {
  if (!cmd.model.IsValid())
    return;
  ++currentStats_.submittedStatic;

  // Eleva levemente o centro da esfera para objetos cujo pivô fica na base
  // (árvores/muros/colunas)
  const float maxAxisScale = std::max(
      {std::fabs(cmd.scale.x), std::fabs(cmd.scale.y), std::fabs(cmd.scale.z)});
  const float sphereRadius =
      std::max(1.5f, cmd.cullRadius * maxAxisScale * 1.25f);
  const Vector3 sphereCenter{
      cmd.position.x, cmd.position.y + sphereRadius * 0.35f, cmd.position.z};

  if (!frustum_.ContainsSphere(sphereCenter, sphereRadius, cmd.maxDrawDist)) {
    ++currentStats_.culledByFrustum;
    return;
  }
  ++currentStats_.visibleStatic;
  opaqueQueue_.push_back(cmd);
}

void RenderingServer::SubmitTranslucentMesh(const StaticMeshCmd &cmd) {
  if (!cmd.model.IsValid())
    return;
  ++currentStats_.submittedStatic;

  const float sphereRadius = std::max(2.0f, cmd.cullRadius * 1.25f);
  if (!frustum_.ContainsSphere(cmd.position, sphereRadius, cmd.maxDrawDist)) {
    ++currentStats_.culledByFrustum;
    return;
  }
  ++currentStats_.visibleStatic;
  const float distSq = Vector3DistanceSqr(cmd.position, activeCamera_.position);
  translucentQueue_.push_back(QueuedTranslucentMesh{cmd, distSq});
}

void RenderingServer::SubmitSkinnedActor(const SkinnedActorCmd &cmd) {
  if (!cmd.bodyRig.IsValid())
    return;
  // Se não for o jogador local em 1ª pessoa, aplica Frustum Culling na esfera
  // do personagem
  if (!cmd.hideHeadSubmeshes) {
    const float r = std::max(1.8f, cmd.cullRadius * cmd.scale);
    const Vector3 center{cmd.position.x, cmd.position.y + r * 0.5f,
                         cmd.position.z};
    if (!frustum_.ContainsSphere(center, r, cmd.maxDrawDist)) {
      ++currentStats_.culledByFrustum;
      return;
    }
  }
  ++currentStats_.visibleActors;
  skinnedQueue_.push_back(cmd);
}

void RenderingServer::SubmitVfxOrb(const VfxOrbCmd &cmd) {
  if (!frustum_.ContainsSphere(cmd.position, std::max(0.5f, cmd.radius * 2.0f),
                               140.0f))
    return;
  vfxOrbQueue_.push_back(cmd);
}

void RenderingServer::SubmitVfxParticle(const Vector3 &position, float radius,
                                        Color color) {
  if (radius <= 0.002f)
    return;
  if (!frustum_.ContainsSphere(position, std::max(0.35f, radius * 2.0f),
                               110.0f))
    return;
  vfxParticleQueue_.push_back(QueuedParticle{position, radius, color});
}

void RenderingServer::SubmitVfxWireCylinder(const VfxWireCylinderCmd &cmd) {
  const float r = std::max({cmd.radiusTop, cmd.radiusBottom, cmd.height});
  if (!frustum_.ContainsSphere(cmd.position, r + 1.0f, 180.0f))
    return;
  vfxCylinderQueue_.push_back(cmd);
}

// ---------------------------------------------------------------- Render
// Passes Execution

void RenderingServer::AnimateRigIfNeeded(SkinnedRigResource &rig,
                                         size_t clipIdx, int frame) {
  if (!rig.hasClip[clipIdx] || !rig.model)
    return;
  const uint32_t c = static_cast<uint32_t>(clipIdx);
  if (rig.lastAnimatedClip == c && rig.lastAnimatedFrame == frame) {
    return; // Pose já está aplicada nos buffers do modelo neste frame!
  }
  UpdateModelAnimation(*rig.model, rig.clips[clipIdx], frame);
  rig.lastAnimatedClip = c;
  rig.lastAnimatedFrame = frame;
  ++currentStats_.skinningUpdates;
}

void RenderingServer::ExecuteOpaqueSceneryPass() {
  if (opaqueQueue_.empty() || !assets_)
    return;

  // Batching/Sorting por ModelHandle: minimiza trocas de VAO e texturas no
  // driver OpenGL
  std::sort(opaqueQueue_.begin(), opaqueQueue_.end(),
            [](const StaticMeshCmd &a, const StaticMeshCmd &b) {
              return a.model.index < b.model.index;
            });

  ModelHandle cachedHandle{};
  Model *cachedModel = nullptr;
  float currentOffset = 0.0f;
  for (const auto &cmd : opaqueQueue_) {
    if (!(cmd.model == cachedHandle)) {
      cachedHandle = cmd.model;
      cachedModel = assets_->GetModel(cachedHandle);
    }
    if (!cachedModel)
      continue;
    if (shaderReady_ && surfaceOffsetLoc_ >= 0 &&
        cmd.surfaceOffset != currentOffset) {
      currentOffset = cmd.surfaceOffset;
      SetShaderValue(toonShader_, surfaceOffsetLoc_, &currentOffset,
                     SHADER_UNIFORM_FLOAT);
    }
    if (cmd.hiddenMeshMask == 0) {
      DrawModelEx(*cachedModel, cmd.position, cmd.rotationAxis, cmd.rotationDeg,
                  cmd.scale, cmd.tint);
    } else {
      const Matrix matScale =
          MatrixScale(cmd.scale.x, cmd.scale.y, cmd.scale.z);
      const Matrix matRot =
          MatrixRotate(cmd.rotationAxis, cmd.rotationDeg * DEG2RAD);
      const Matrix matTrans =
          MatrixTranslate(cmd.position.x, cmd.position.y, cmd.position.z);
      const Matrix world =
          MatrixMultiply(MatrixMultiply(matScale, matRot), matTrans);
      const Matrix matTransform = MatrixMultiply(cachedModel->transform, world);
      for (int m = 0; m < cachedModel->meshCount; ++m) {
        if (m < 32 && ((cmd.hiddenMeshMask >> m) & 1u))
          continue;
        Material mat = cachedModel->materials[cachedModel->meshMaterial[m]];
        mat.maps[MATERIAL_MAP_DIFFUSE].color = cmd.tint;
        DrawMesh(cachedModel->meshes[m], mat, matTransform);
      }
    }
  }
  if (shaderReady_ && surfaceOffsetLoc_ >= 0 && currentOffset != 0.0f) {
    float zero = 0.0f;
    SetShaderValue(toonShader_, surfaceOffsetLoc_, &zero, SHADER_UNIFORM_FLOAT);
  }
}

void RenderingServer::ExecuteSkinnedActorsPass() {
  if (skinnedQueue_.empty() || !assets_)
    return;

  // Agrupa atores pelo mesmo Rig + Clip para maximizar reuso de pose no cache
  // de skinning
  std::sort(skinnedQueue_.begin(), skinnedQueue_.end(),
            [](const SkinnedActorCmd &a, const SkinnedActorCmd &b) {
              if (a.bodyRig.index != b.bodyRig.index)
                return a.bodyRig.index < b.bodyRig.index;
              return a.clipSlot < b.clipSlot;
            });

  for (const auto &cmd : skinnedQueue_) {
    SkinnedRigResource *body = GetRig(cmd.bodyRig);
    if (!body)
      continue;

    size_t clipIdx =
        (cmd.clipSlot < kMaxRigClips && body->hasClip[cmd.clipSlot])
            ? cmd.clipSlot
            : 0;
    int animFrame = 0;
    if (body->hasClip[clipIdx]) {
      const ModelAnimation &anim = body->clips[clipIdx];
      if (cmd.useNormalizedClipProgress && anim.frameCount > 1) {
        const float p = std::clamp(cmd.clipProgress01, 0.0f, 1.0f);
        animFrame =
            static_cast<int>(p * static_cast<float>(anim.frameCount - 1));
      } else if (anim.frameCount > 0) {
        const int raw = static_cast<int>(std::max(0.0f, cmd.animPhaseFrames));
        animFrame = raw % anim.frameCount;
      }
      AnimateRigIfNeeded(*body, clipIdx, animFrame);
    }

    const Matrix matScale = MatrixScale(cmd.scale, cmd.scale, cmd.scale);
    const Matrix matRot = MatrixRotateY(cmd.yawDeg * DEG2RAD);
    const Matrix matTrans =
        MatrixTranslate(cmd.position.x, cmd.position.y, cmd.position.z);
    const Matrix actorWorld =
        MatrixMultiply(MatrixMultiply(matScale, matRot), matTrans);

    if (cmd.hideHeadSubmeshes) {
      const Matrix matTransform =
          MatrixMultiply(body->model->transform, actorWorld);
      for (int m = 0; m < body->model->meshCount; ++m) {
        if (m < static_cast<int>(body->hideIn1P.size()) && body->hideIn1P[m])
          continue;
        Material mat = body->model->materials[body->model->meshMaterial[m]];
        mat.maps[MATERIAL_MAP_DIFFUSE].color = cmd.bodyTint;
        DrawMesh(body->model->meshes[m], mat, matTransform);
      }
    } else {
      const Vector3 scaleVec{cmd.scale, cmd.scale, cmd.scale};
      DrawModelEx(*body->model, cmd.position, Vector3{0.0f, 1.0f, 0.0f},
                  cmd.yawDeg, scaleVec, cmd.bodyTint);

      if (SkinnedRigResource *head = GetRig(cmd.headRig)) {
        const size_t hClip = head->hasClip[clipIdx] ? clipIdx : 0;
        if (head->hasClip[hClip] && head->clips[hClip].frameCount > 0) {
          AnimateRigIfNeeded(*head, hClip,
                             animFrame % head->clips[hClip].frameCount);
        }
        DrawModelEx(*head->model, cmd.position, Vector3{0.0f, 1.0f, 0.0f},
                    cmd.yawDeg, scaleVec, WHITE);
      }

      if (SkinnedRigResource *hair = GetRig(cmd.hairRig)) {
        const size_t hrClip = hair->hasClip[clipIdx] ? clipIdx : 0;
        if (hair->hasClip[hrClip] && hair->clips[hrClip].frameCount > 0) {
          AnimateRigIfNeeded(*hair, hrClip,
                             animFrame % hair->clips[hrClip].frameCount);
        }
        DrawModelEx(*hair->model, cmd.position, Vector3{0.0f, 1.0f, 0.0f},
                    cmd.yawDeg, scaleVec, WHITE);
      }
    }

    if (cmd.weaponModel.IsValid() && body->handSlotBoneIdx >= 0 &&
        body->hasClip[clipIdx]) {
      if (const Model *wm = assets_->GetModel(cmd.weaponModel)) {
        const Transform &bt =
            body->clips[clipIdx].framePoses[animFrame][body->handSlotBoneIdx];
        const float wSc = cmd.weaponScale;
        const Matrix localGrip = MatrixMultiply(MatrixScale(wSc, wSc, wSc),
                                                MatrixRotateX(90.0f * DEG2RAD));
        const Matrix boneMat = MatrixMultiply(
            MatrixMultiply(MatrixScale(bt.scale.x, bt.scale.y, bt.scale.z),
                           QuaternionToMatrix(bt.rotation)),
            MatrixTranslate(bt.translation.x, bt.translation.y,
                            bt.translation.z));
        const Matrix weaponWorld =
            MatrixMultiply(MatrixMultiply(localGrip, boneMat), actorWorld);
        for (int m = 0; m < wm->meshCount; ++m) {
          DrawMesh(wm->meshes[m], wm->materials[wm->meshMaterial[m]],
                   weaponWorld);
        }
      }
    }
  }
}

void RenderingServer::ExecuteTranslucentMeshPass() {
  if (translucentQueue_.empty() || !assets_)
    return;

  // Ordenação back-to-front para alpha blending correto
  std::sort(translucentQueue_.begin(), translucentQueue_.end(),
            [](const QueuedTranslucentMesh &a, const QueuedTranslucentMesh &b) {
              return a.distSq > b.distSq;
            });

  for (const auto &item : translucentQueue_) {
    if (Model *m = assets_->GetModel(item.cmd.model)) {
      DrawModelEx(*m, item.cmd.position, item.cmd.rotationAxis,
                  item.cmd.rotationDeg, item.cmd.scale, item.cmd.tint);
    }
  }
}

void RenderingServer::ExecuteUnlitVfxPass() {
  for (const auto &orb : vfxOrbQueue_) {
    DrawSphere(orb.position, orb.radius, orb.outerColor);
    if (orb.coreScale > 0.0f) {
      DrawSphere(orb.position, orb.radius * orb.coreScale, orb.coreColor);
    }
  }
  for (const auto &pt : vfxParticleQueue_) {
    DrawSphere(pt.position, pt.radius, pt.color);
  }
  for (const auto &cyl : vfxCylinderQueue_) {
    DrawCylinderWires(cyl.position, cyl.radiusTop, cyl.radiusBottom, cyl.height,
                      cyl.slices, cyl.color);
  }
  currentStats_.vfxPrimitives =
      static_cast<uint32_t>(vfxOrbQueue_.size() + vfxParticleQueue_.size() +
                            vfxCylinderQueue_.size());
}

void RenderingServer::ExecuteScenePasses() {
  ClearBackground(clearColor_);
  BeginMode3D(activeCamera_);

  if (shaderReady_) {
    const float viewValues[3] = {activeCamera_.position.x,
                                 activeCamera_.position.y,
                                 activeCamera_.position.z};
    SetShaderValue(toonShader_, viewPosLoc_, viewValues, SHADER_UNIFORM_VEC3);
    int one = 1;
    SetShaderValue(toonShader_, ignoreVColLoc_, &one, SHADER_UNIFORM_INT);
    BeginShaderMode(toonShader_);
  }

  // Pass 1: Geometria Estática Opaca (ordenada por ModelHandle)
  ExecuteOpaqueSceneryPass();

  // Pass 2: Atores Skinned + Equipamentos acoplados a ossos
  ExecuteSkinnedActorsPass();

  // Pass 3: Malhas Translúcidas (ordenadas back-to-front)
  ExecuteTranslucentMeshPass();

  if (shaderReady_) {
    int zero = 0;
    SetShaderValue(toonShader_, ignoreVColLoc_, &zero, SHADER_UNIFORM_INT);
    EndShaderMode();
  }

  // Pass 4: VFX Mágicos Emissivos / Unlit (orbes, partículas, ondas, pings)
  ExecuteUnlitVfxPass();

  // Pass 5: Debug draw (por cima do VFX, sem toon shader)
  debug_.Execute();
  debug_.Clear();

  EndMode3D();
  lastStats_ = currentStats_;
}

} // namespace engine
