#include "rendering_server.h"
#include "raymath.h"
#include "rlgl.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <unordered_map>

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
uniform vec3 dirLightColor;
uniform float dirLightIntensity;
uniform int pointLightCount;
uniform vec3 pointLightPos[8];
uniform vec3 pointLightColor[8];
uniform vec2 pointLightParams[8]; // x = range, y = intensity
uniform vec3 fogColor;
uniform vec3 fogParams; // x = start, y = end, z = maxDensity
uniform float ambientFloor;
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
    vec3 lightTint  = mix(coolShadow, warmLight, bandLow) * dirLightColor;

    vec3 pointAccum = vec3(0.0);
    int pCount = clamp(pointLightCount, 0, 8);
    for (int i = 0; i < pCount; ++i) {
        vec3 toLight = pointLightPos[i] - fragPosition;
        float d = length(toLight);
        float rng = max(pointLightParams[i].x, 0.01);
        if (d < rng) {
            vec3 pL = toLight / max(d, 0.0001);
            float atten = 1.0 - (d / rng);
            atten = atten * atten;
            float pNdl = max(dot(N, pL), 0.0);
            float pToon = smoothstep(0.05, 0.35, pNdl) * 0.75 + pNdl * 0.25;
            pointAccum += pointLightColor[i] * (pointLightParams[i].y * atten * pToon);
        }
    }

    float rim = 1.0 - max(dot(N, V), 0.0);
    float rimFactor = smoothstep(0.70, 0.93, rim) * 0.12;

    vec3 vCol = (ignoreVertexColor != 0) ? vec3(1.0) : fragColor.rgb;
    vec3 baseColor = texelColor.rgb * vCol * colDiffuse.rgb;
    vec3 dirContrib = baseColor * toon * lightTint * max(dirLightIntensity, 0.0);
    vec3 amb = baseColor * max(ambientFloor, 0.04);
    vec3 color = max(dirContrib, amb) + baseColor * pointAccum + vec3(rimFactor);

    float dist = length(viewPos - fragPosition);
    float fogFactor = smoothstep(fogParams.x, max(fogParams.y, fogParams.x + 1.0), dist) * fogParams.z;
    color = mix(color, fogColor, fogFactor);

    finalColor = vec4(color, alpha);
}
)";

constexpr const char *kBloomFragmentShader = R"(
#version 330
in vec2 fragTexCoord;
in vec4 fragColor;
uniform sampler2D texture0;
uniform float bloomThreshold;
uniform float bloomIntensity;
uniform vec2 texelSize;
out vec4 finalColor;

vec3 ExtractBright(vec3 c) {
    float lum = max(c.r, max(c.g, c.b));
    float soft = smoothstep(bloomThreshold, bloomThreshold + 0.35, lum);
    return c * soft;
}

void main() {
    vec4 base = texture(texture0, fragTexCoord);
    vec3 acc = vec3(0.0);
    // 9-tap wide emissive glow kernel
    for (int x = -2; x <= 2; ++x) {
        for (int y = -2; y <= 2; ++y) {
            vec2 off = vec2(float(x), float(y)) * texelSize * 2.5;
            acc += ExtractBright(texture(texture0, fragTexCoord + off).rgb);
        }
    }
    acc /= 25.0;
    finalColor = vec4(base.rgb + acc * bloomIntensity, base.a);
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
  vfxParticleQueue_.reserve(1024);
  vfxCylinderQueue_.reserve(64);
  vfxRingQueue_.reserve(128);
  vfxBeamQueue_.reserve(128);
  vfxBoxQueue_.reserve(128);
  submittedPointLights_.reserve(64);

  toonShaderHandle_ = assets.LoadShaderFromSource(
      "engine_toon", kToonVertexShader, kToonFragmentShader);
  if (Shader *shader = assets.GetShader(toonShaderHandle_)) {
    toonShader_ = *shader;
    viewPosLoc_ = GetShaderLocation(toonShader_, "viewPos");
    lightDirLoc_ = GetShaderLocation(toonShader_, "lightDir");
    dirLightColorLoc_ = GetShaderLocation(toonShader_, "dirLightColor");
    dirLightIntensityLoc_ = GetShaderLocation(toonShader_, "dirLightIntensity");
    pointLightCountLoc_ = GetShaderLocation(toonShader_, "pointLightCount");
    pointLightPosLoc_ = GetShaderLocation(toonShader_, "pointLightPos");
    pointLightColorLoc_ = GetShaderLocation(toonShader_, "pointLightColor");
    pointLightParamsLoc_ = GetShaderLocation(toonShader_, "pointLightParams");
    fogColorLoc_ = GetShaderLocation(toonShader_, "fogColor");
    fogParamsLoc_ = GetShaderLocation(toonShader_, "fogParams");
    ambientFloorLoc_ = GetShaderLocation(toonShader_, "ambientFloor");
    ignoreVColLoc_ = GetShaderLocation(toonShader_, "ignoreVertexColor");
    surfaceOffsetLoc_ = GetShaderLocation(toonShader_, "surfaceOffset");

    ResetDefaultLights();
    int one = 1;
    SetShaderValue(toonShader_, ignoreVColLoc_, &one, SHADER_UNIFORM_INT);
    float zeroOffset = 0.0f;
    SetShaderValue(toonShader_, surfaceOffsetLoc_, &zeroOffset,
                   SHADER_UNIFORM_FLOAT);
    shaderReady_ = true;
  }

  bloomShaderHandle_ = assets.LoadShaderFromSource(
      "engine_bloom", nullptr, kBloomFragmentShader);
  if (Shader *bs = assets.GetShader(bloomShaderHandle_)) {
    bloomShader_ = *bs;
    bloomThresholdLoc_ = GetShaderLocation(bloomShader_, "bloomThreshold");
    bloomIntensityLoc_ = GetShaderLocation(bloomShader_, "bloomIntensity");
    bloomTexelLoc_ = GetShaderLocation(bloomShader_, "texelSize");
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

  if (postRt_.id != 0) {
    UnloadRenderTexture(postRt_);
    postRt_ = {};
  }
  postW_ = 0;
  postH_ = 0;
  postActive_ = false;
  if (assets_ && bloomShaderHandle_.IsValid()) {
    assets_->Release(bloomShaderHandle_);
  }
  bloomShaderHandle_ = {};
  bloomShader_ = {};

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

void RenderingServer::UpdateSkinnedModel(Model &model,
                                         const ModelAnimation &anim,
                                         int frame) {
  if (anim.frameCount <= 0 || !anim.bones || !anim.framePoses)
    return;

  UpdateModelAnimationBones(model, anim, frame);

  for (int m = 0; m < model.meshCount; ++m) {
    Mesh &mesh = model.meshes[m];
    if (!mesh.vertices || !mesh.animVertices || !mesh.boneIds ||
        !mesh.boneWeights || !mesh.boneMatrices || mesh.vertexCount <= 0) {
      continue;
    }

    bool updated = false;
    const int vValues = mesh.vertexCount * 3;
    int boneCounter = 0;
    const bool hasNormals = (mesh.normals != nullptr && mesh.animNormals != nullptr);

    for (int v = 0; v < vValues; v += 3) {
      float vx = 0.0f, vy = 0.0f, vz = 0.0f;
      float nx = 0.0f, ny = 0.0f, nz = 0.0f;

      const float baseVx = mesh.vertices[v];
      const float baseVy = mesh.vertices[v + 1];
      const float baseVz = mesh.vertices[v + 2];
      const float baseNx = hasNormals ? mesh.normals[v] : 0.0f;
      const float baseNy = hasNormals ? mesh.normals[v + 1] : 0.0f;
      const float baseNz = hasNormals ? mesh.normals[v + 2] : 0.0f;

      for (int j = 0; j < 4; ++j, ++boneCounter) {
        const float w = mesh.boneWeights[boneCounter];
        if (w == 0.0f)
          continue;
        const int boneId = mesh.boneIds[boneCounter];
        if (boneId < 0 || boneId >= mesh.boneCount)
          continue;

        const Matrix &bm = mesh.boneMatrices[boneId];
        // Posição: transformação afim completa (4x4)
        vx += (bm.m0 * baseVx + bm.m4 * baseVy + bm.m8 * baseVz + bm.m12) * w;
        vy += (bm.m1 * baseVx + bm.m5 * baseVy + bm.m9 * baseVz + bm.m13) * w;
        vz += (bm.m2 * baseVx + bm.m6 * baseVy + bm.m10 * baseVz + bm.m14) * w;
        updated = true;

        // Normal: apenas parte linear 3x3 (sem translação m12/m13/m14!)
        if (hasNormals) {
          nx += (bm.m0 * baseNx + bm.m4 * baseNy + bm.m8 * baseNz) * w;
          ny += (bm.m1 * baseNx + bm.m5 * baseNy + bm.m9 * baseNz) * w;
          nz += (bm.m2 * baseNx + bm.m6 * baseNy + bm.m10 * baseNz) * w;
        }
      }

      mesh.animVertices[v] = vx;
      mesh.animVertices[v + 1] = vy;
      mesh.animVertices[v + 2] = vz;

      if (hasNormals) {
        const float lenSq = nx * nx + ny * ny + nz * nz;
        if (lenSq > 1e-10f) {
          const float invLen = 1.0f / std::sqrt(lenSq);
          mesh.animNormals[v] = nx * invLen;
          mesh.animNormals[v + 1] = ny * invLen;
          mesh.animNormals[v + 2] = nz * invLen;
        } else {
          mesh.animNormals[v] = baseNx;
          mesh.animNormals[v + 1] = baseNy;
          mesh.animNormals[v + 2] = baseNz;
        }
      }
    }

    if (updated && mesh.vboId != nullptr) {
      if (mesh.vboId[0] != 0) {
        rlUpdateVertexBuffer(mesh.vboId[0], mesh.animVertices,
                             mesh.vertexCount * 3 * sizeof(float), 0);
      }
      if (hasNormals && mesh.vboId[2] != 0) {
        rlUpdateVertexBuffer(mesh.vboId[2], mesh.animNormals,
                             mesh.vertexCount * 3 * sizeof(float), 0);
      }
    }
  }
}

namespace {

struct OccluderTri {
  Vector3 a, b, c;
  Vector3 normal;
};

struct CellKey {
  int32_t x, y, z;
  bool operator==(const CellKey &o) const {
    return x == o.x && y == o.y && z == o.z;
  }
};

struct CellKeyHash {
  size_t operator()(const CellKey &k) const noexcept {
    uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(k.x)) *
                 73856093ull;
    h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.y)) * 19349663ull;
    h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.z)) * 83492791ull;
    return static_cast<size_t>(h);
  }
};

Vector3 ClosestPointOnTriangle(const Vector3 &p, const Vector3 &a,
                               const Vector3 &b, const Vector3 &c) {
  const Vector3 ab = Vector3Subtract(b, a);
  const Vector3 ac = Vector3Subtract(c, a);
  const Vector3 ap = Vector3Subtract(p, a);
  const float d1 = Vector3DotProduct(ab, ap);
  const float d2 = Vector3DotProduct(ac, ap);
  if (d1 <= 0.0f && d2 <= 0.0f)
    return a;

  const Vector3 bp = Vector3Subtract(p, b);
  const float d3 = Vector3DotProduct(ab, bp);
  const float d4 = Vector3DotProduct(ac, bp);
  if (d3 >= 0.0f && d4 <= d3)
    return b;

  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
    const float v = d1 / (d1 - d3);
    return Vector3Add(a, Vector3Scale(ab, v));
  }

  const Vector3 cp = Vector3Subtract(p, c);
  const float d5 = Vector3DotProduct(ab, cp);
  const float d6 = Vector3DotProduct(ac, cp);
  if (d6 >= 0.0f && d5 <= d6)
    return c;

  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
    const float w = d2 / (d2 - d6);
    return Vector3Add(a, Vector3Scale(ac, w));
  }

  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
    const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return Vector3Add(b, Vector3Scale(Vector3Subtract(c, b), w));
  }

  const float denom = 1.0f / (va + vb + vc);
  const float v = vb * denom;
  const float w = vc * denom;
  return Vector3Add(a, Vector3Add(Vector3Scale(ab, v), Vector3Scale(ac, w)));
}

} // namespace

void RenderingServer::ComputeOcclusionMaskIndices(
    const Model &baseModel, const OccluderInput *occluders,
    size_t occluderCount, const OcclusionMaskParams &params,
    std::vector<std::vector<unsigned short>> &outIndices,
    std::vector<bool> &outSubmeshMasked) {
  outIndices.assign(static_cast<size_t>(std::max(0, baseModel.meshCount)), {});
  outSubmeshMasked.assign(static_cast<size_t>(std::max(0, baseModel.meshCount)),
                          false);

  if (baseModel.meshCount <= 0 || !baseModel.meshes || !occluders ||
      occluderCount == 0) {
    return;
  }

  constexpr float kCellSize = 0.06f;
  const float invCell = 1.0f / kCellSize;
  auto toCell = [invCell](float v) -> int32_t {
    return static_cast<int32_t>(std::floor(v * invCell));
  };

  std::vector<OccluderTri> tris;
  std::unordered_map<CellKey, std::vector<uint32_t>, CellKeyHash> grid;

  for (size_t oi = 0; oi < occluderCount; ++oi) {
    const Model *om = occluders[oi].model;
    if (!om || !om->meshes)
      continue;
    const uint32_t hideMask = occluders[oi].hiddenMeshMask;

    for (int m = 0; m < om->meshCount; ++m) {
      if (m < 32 && ((hideMask >> m) & 1u))
        continue;
      const Mesh &mesh = om->meshes[m];
      if (!mesh.vertices || !mesh.normals || mesh.vertexCount <= 0 ||
          mesh.triangleCount <= 0) {
        continue;
      }

      const int triCount = mesh.triangleCount;
      for (int t = 0; t < triCount; ++t) {
        const int i0 = mesh.indices ? mesh.indices[t * 3 + 0] : (t * 3 + 0);
        const int i1 = mesh.indices ? mesh.indices[t * 3 + 1] : (t * 3 + 1);
        const int i2 = mesh.indices ? mesh.indices[t * 3 + 2] : (t * 3 + 2);
        if (i0 >= mesh.vertexCount || i1 >= mesh.vertexCount ||
            i2 >= mesh.vertexCount) {
          continue;
        }

        const Vector3 a{mesh.vertices[i0 * 3], mesh.vertices[i0 * 3 + 1],
                        mesh.vertices[i0 * 3 + 2]};
        const Vector3 b{mesh.vertices[i1 * 3], mesh.vertices[i1 * 3 + 1],
                        mesh.vertices[i1 * 3 + 2]};
        const Vector3 c{mesh.vertices[i2 * 3], mesh.vertices[i2 * 3 + 1],
                        mesh.vertices[i2 * 3 + 2]};

        const Vector3 nSum{
            mesh.normals[i0 * 3] + mesh.normals[i1 * 3] + mesh.normals[i2 * 3],
            mesh.normals[i0 * 3 + 1] + mesh.normals[i1 * 3 + 1] +
                mesh.normals[i2 * 3 + 1],
            mesh.normals[i0 * 3 + 2] + mesh.normals[i1 * 3 + 2] +
                mesh.normals[i2 * 3 + 2]};
        const float nLenSq = Vector3LengthSqr(nSum);
        if (nLenSq < 1e-10f)
          continue;
        const Vector3 n = Vector3Scale(nSum, 1.0f / std::sqrt(nLenSq));

        const uint32_t triIdx = static_cast<uint32_t>(tris.size());
        tris.push_back(OccluderTri{a, b, c, n});

        const int32_t x0 = toCell(std::min({a.x, b.x, c.x}));
        const int32_t x1 = toCell(std::max({a.x, b.x, c.x}));
        const int32_t y0 = toCell(std::min({a.y, b.y, c.y}));
        const int32_t y1 = toCell(std::max({a.y, b.y, c.y}));
        const int32_t z0 = toCell(std::min({a.z, b.z, c.z}));
        const int32_t z1 = toCell(std::max({a.z, b.z, c.z}));
        for (int32_t gx = x0; gx <= x1; ++gx) {
          for (int32_t gy = y0; gy <= y1; ++gy) {
            for (int32_t gz = z0; gz <= z1; ++gz) {
              grid[CellKey{gx, gy, gz}].push_back(triIdx);
            }
          }
        }
      }
    }
  }

  if (tris.empty())
    return;

  const float maxTangSq = params.maxTangentDist * params.maxTangentDist;
  const int minCovered = std::clamp(params.minCoveredVerts, 1, 3);
  std::vector<uint8_t> covered;

  for (int m = 0; m < baseModel.meshCount; ++m) {
    const Mesh &mesh = baseModel.meshes[m];
    if (!mesh.vertices || !mesh.normals || !mesh.indices ||
        mesh.vertexCount <= 0 || mesh.triangleCount <= 0) {
      continue;
    }

    covered.assign(static_cast<size_t>(mesh.vertexCount), 0);
    for (int v = 0; v < mesh.vertexCount; ++v) {
      const Vector3 bp{mesh.vertices[v * 3], mesh.vertices[v * 3 + 1],
                       mesh.vertices[v * 3 + 2]};
      const Vector3 bn{mesh.normals[v * 3], mesh.normals[v * 3 + 1],
                       mesh.normals[v * 3 + 2]};

      const int32_t cx = toCell(bp.x);
      const int32_t cy = toCell(bp.y);
      const int32_t cz = toCell(bp.z);
      bool isCov = false;

      for (int32_t dx = -1; dx <= 1 && !isCov; ++dx) {
        for (int32_t dy = -1; dy <= 1 && !isCov; ++dy) {
          for (int32_t dz = -1; dz <= 1 && !isCov; ++dz) {
            auto it = grid.find(CellKey{cx + dx, cy + dy, cz + dz});
            if (it == grid.end())
              continue;
            for (uint32_t triIdx : it->second) {
              const OccluderTri &tri = tris[triIdx];
              if (Vector3DotProduct(bn, tri.normal) < params.minNormalDot)
                continue;
              const Vector3 q =
                  ClosestPointOnTriangle(bp, tri.a, tri.b, tri.c);
              const Vector3 diff = Vector3Subtract(bp, q);
              const float vn = Vector3DotProduct(diff, tri.normal);
              if (vn < -params.maxInsideDist || vn > params.maxOutsideDist)
                continue;
              const Vector3 tang =
                  Vector3Subtract(diff, Vector3Scale(tri.normal, vn));
              if (Vector3LengthSqr(tang) <= maxTangSq) {
                isCov = true;
                break;
              }
            }
          }
        }
      }
      covered[static_cast<size_t>(v)] = isCov ? 1 : 0;
    }

    std::vector<unsigned short> filtered;
    filtered.reserve(static_cast<size_t>(mesh.triangleCount) * 3);
    int hiddenCount = 0;
    for (int t = 0; t < mesh.triangleCount; ++t) {
      const unsigned short i0 = mesh.indices[t * 3 + 0];
      const unsigned short i1 = mesh.indices[t * 3 + 1];
      const unsigned short i2 = mesh.indices[t * 3 + 2];
      const int covVerts =
          static_cast<int>(covered[i0]) + static_cast<int>(covered[i1]) +
          static_cast<int>(covered[i2]);
      if (covVerts >= minCovered) {
        ++hiddenCount;
        continue;
      }
      filtered.push_back(i0);
      filtered.push_back(i1);
      filtered.push_back(i2);
    }

    if (hiddenCount > 0) {
      outSubmeshMasked[static_cast<size_t>(m)] = true;
      outIndices[static_cast<size_t>(m)] = std::move(filtered);
    }
  }
}

ModelOcclusionMask RenderingServer::BuildOcclusionMaskGPU(
    const Model &baseModel, const OccluderInput *occluders,
    size_t occluderCount, const OcclusionMaskParams &params) {
  ModelOcclusionMask mask;
  if (baseModel.meshCount <= 0 || !baseModel.meshes)
    return mask;

  std::vector<std::vector<unsigned short>> filteredIndices;
  std::vector<bool> submeshMasked;
  ComputeOcclusionMaskIndices(baseModel, occluders, occluderCount, params,
                              filteredIndices, submeshMasked);

  bool anyMasked = false;
  for (bool b : submeshMasked) {
    if (b) {
      anyMasked = true;
      break;
    }
  }
  if (!anyMasked)
    return mask;

  mask.submeshes.resize(static_cast<size_t>(baseModel.meshCount));
  for (int m = 0; m < baseModel.meshCount; ++m) {
    const size_t idx = static_cast<size_t>(m);
    if (!submeshMasked[idx])
      continue;
    auto &sub = mask.submeshes[idx];
    sub.masked = true;
    sub.triangleCount = static_cast<int>(filteredIndices[idx].size() / 3);
    if (!filteredIndices[idx].empty()) {
      sub.eboId = rlLoadVertexBufferElement(
          filteredIndices[idx].data(),
          static_cast<int>(filteredIndices[idx].size() *
                           sizeof(unsigned short)),
          false);
    }
  }
  return mask;
}

void RenderingServer::UnloadOcclusionMaskGPU(ModelOcclusionMask &mask) {
  for (auto &sub : mask.submeshes) {
    if (sub.eboId != 0) {
      rlUnloadVertexBuffer(sub.eboId);
      sub.eboId = 0;
    }
  }
  mask.submeshes.clear();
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

void RenderingServer::SetDirectionalLight(const DirectionalLightData &light) {
  dirLight_ = light;
  if (Vector3LengthSqr(dirLight_.direction) > 1e-6f) {
    dirLight_.direction = Vector3Normalize(dirLight_.direction);
  } else {
    dirLight_.direction = Vector3Normalize(Vector3{0.52f, 0.86f, 0.42f});
  }
}

void RenderingServer::SetPointLights(const PointLightData *lights, int count) {
  pointLightCount_ =
      (lights && count > 0) ? std::min(count, kMaxPointLights) : 0;
  for (int i = 0; i < pointLightCount_; ++i) {
    pointLights_[static_cast<size_t>(i)] = lights[i];
  }
}

void RenderingServer::SubmitPointLight(const PointLightData &light) {
  submittedPointLights_.push_back(light);
}

void RenderingServer::SetAtmosphere(const AtmosphereConfig &atm) {
  atmosphere_ = atm;
}

void RenderingServer::SetBloomEnabled(bool enabled, float threshold,
                                      float intensity) {
  bloomEnabled_ = enabled;
  bloomThreshold_ = std::clamp(threshold, 0.1f, 2.0f);
  bloomIntensity_ = std::clamp(intensity, 0.0f, 3.0f);
}

void RenderingServer::BeginPostProcess(int width, int height) {
  if (!bloomEnabled_ || bloomShader_.id == 0 || width < 16 || height < 16) {
    postActive_ = false;
    return;
  }
  if (postRt_.id == 0 || postW_ != width || postH_ != height) {
    if (postRt_.id != 0)
      UnloadRenderTexture(postRt_);
    postRt_ = LoadRenderTexture(width, height);
    SetTextureFilter(postRt_.texture, TEXTURE_FILTER_BILINEAR);
    postW_ = width;
    postH_ = height;
  }
  BeginTextureMode(postRt_);
  postActive_ = true;
}

void RenderingServer::EndPostProcess() {
  if (!postActive_)
    return;
  EndTextureMode();
  postActive_ = false;

  const float texel[2] = {1.0f / static_cast<float>(std::max(1, postW_)),
                          1.0f / static_cast<float>(std::max(1, postH_))};
  SetShaderValue(bloomShader_, bloomThresholdLoc_, &bloomThreshold_,
                 SHADER_UNIFORM_FLOAT);
  SetShaderValue(bloomShader_, bloomIntensityLoc_, &bloomIntensity_,
                 SHADER_UNIFORM_FLOAT);
  SetShaderValue(bloomShader_, bloomTexelLoc_, texel, SHADER_UNIFORM_VEC2);

  BeginShaderMode(bloomShader_);
  DrawTextureRec(postRt_.texture,
                 Rectangle{0.0f, 0.0f, static_cast<float>(postW_),
                           -static_cast<float>(postH_)},
                 Vector2{0.0f, 0.0f}, WHITE);
  EndShaderMode();
}

void RenderingServer::ResetDefaultLights() {
  dirLight_ = DirectionalLightData{
      Vector3Normalize(Vector3{0.52f, 0.86f, 0.42f}),
      Color{255, 255, 255, 255}, 1.0f};
  pointLightCount_ = 0;
}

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
  vfxRingQueue_.clear();
  vfxBeamQueue_.clear();
  vfxBoxQueue_.clear();
  submittedPointLights_.clear();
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

void RenderingServer::SubmitVfxRing(const VfxRingCmd &cmd) {
  if (cmd.radius <= 0.01f)
    return;
  if (!frustum_.ContainsSphere(cmd.center, cmd.radius + 0.5f, 160.0f))
    return;
  vfxRingQueue_.push_back(cmd);
}

void RenderingServer::SubmitVfxBeam(const VfxBeamCmd &cmd) {
  const Vector3 mid = Vector3Scale(Vector3Add(cmd.start, cmd.end), 0.5f);
  const float halfLen = Vector3Distance(cmd.start, cmd.end) * 0.5f;
  if (!frustum_.ContainsSphere(mid, halfLen + 0.5f, 180.0f))
    return;
  vfxBeamQueue_.push_back(cmd);
}

void RenderingServer::SubmitVfxBox(const VfxBoxCmd &cmd) {
  const float r = std::max({cmd.size.x, cmd.size.y, cmd.size.z}) * 0.9f;
  if (!frustum_.ContainsSphere(cmd.center, r + 0.5f, 180.0f))
    return;
  vfxBoxQueue_.push_back(cmd);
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
  UpdateSkinnedModel(*rig.model, rig.clips[clipIdx], frame);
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
    const bool hasMask =
        (cmd.occlusionMask != nullptr && cmd.occlusionMask->IsActive());
    if (cmd.hiddenMeshMask == 0 && !hasMask) {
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

        const Mesh &mesh = cachedModel->meshes[m];
        if (hasMask &&
            static_cast<size_t>(m) < cmd.occlusionMask->submeshes.size() &&
            cmd.occlusionMask->submeshes[static_cast<size_t>(m)].masked) {
          const auto &sub =
              cmd.occlusionMask->submeshes[static_cast<size_t>(m)];
          if (sub.triangleCount <= 0 || sub.eboId == 0)
            continue;
          Mesh maskedMesh = mesh;
          maskedMesh.triangleCount = sub.triangleCount;
          if (mesh.vaoId > 0) {
            rlEnableVertexArray(mesh.vaoId);
            rlEnableVertexBufferElement(sub.eboId);
            rlDisableVertexArray();
          }
          DrawMesh(maskedMesh, mat, matTransform);
          if (mesh.vaoId > 0 && mesh.vboId != nullptr) {
            rlEnableVertexArray(mesh.vaoId);
            rlEnableVertexBufferElement(
                mesh.vboId[RL_DEFAULT_SHADER_ATTRIB_LOCATION_INDICES]);
            rlDisableVertexArray();
          }
        } else {
          DrawMesh(mesh, mat, matTransform);
        }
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
  for (const auto &ring : vfxRingQueue_) {
    const int segs = std::clamp(ring.segments, 8, 48);
    const float step = 2.0f * PI / static_cast<float>(segs);
    Vector3 prev{};
    for (int i = 0; i <= segs; ++i) {
      const float a = step * static_cast<float>(i);
      const Vector3 pt{ring.center.x + std::cos(a) * ring.radius, ring.center.y,
                       ring.center.z + std::sin(a) * ring.radius};
      if (i > 0)
        DrawLine3D(prev, pt, ring.color);
      prev = pt;
    }
  }
  for (const auto &beam : vfxBeamQueue_) {
    DrawCylinderEx(beam.start, beam.end, beam.radius, beam.radius, 8,
                   beam.color);
  }
  for (const auto &bx : vfxBoxQueue_) {
    if (bx.wireOnly)
      DrawCubeWiresV(bx.center, bx.size, bx.color);
    else
      DrawCubeV(bx.center, bx.size, bx.color);
  }
  currentStats_.vfxPrimitives = static_cast<uint32_t>(
      vfxOrbQueue_.size() + vfxParticleQueue_.size() +
      vfxCylinderQueue_.size() + vfxRingQueue_.size() + vfxBeamQueue_.size() +
      vfxBoxQueue_.size());
}

void RenderingServer::ExecuteScenePasses() {
  ClearBackground(clearColor_);
  BeginMode3D(activeCamera_);

  if (shaderReady_) {
    const float viewValues[3] = {activeCamera_.position.x,
                                 activeCamera_.position.y,
                                 activeCamera_.position.z};
    SetShaderValue(toonShader_, viewPosLoc_, viewValues, SHADER_UNIFORM_VEC3);

    const float ld[3] = {dirLight_.direction.x, dirLight_.direction.y,
                         dirLight_.direction.z};
    SetShaderValue(toonShader_, lightDirLoc_, ld, SHADER_UNIFORM_VEC3);
    const float lc[3] = {dirLight_.color.r / 255.0f, dirLight_.color.g / 255.0f,
                         dirLight_.color.b / 255.0f};
    SetShaderValue(toonShader_, dirLightColorLoc_, lc, SHADER_UNIFORM_VEC3);
    SetShaderValue(toonShader_, dirLightIntensityLoc_, &dirLight_.intensity,
                   SHADER_UNIFORM_FLOAT);

    // Se luzes foram submetidas dinamicamente neste frame, seleciona as 8 mais
    // próximas da câmera (zero alocação).
    if (!submittedPointLights_.empty()) {
      const Vector3 camP = activeCamera_.position;
      const size_t n =
          std::min(submittedPointLights_.size(), static_cast<size_t>(kMaxPointLights));
      if (submittedPointLights_.size() > n) {
        std::nth_element(
            submittedPointLights_.begin(),
            submittedPointLights_.begin() + static_cast<ptrdiff_t>(n),
            submittedPointLights_.end(),
            [camP](const PointLightData &a, const PointLightData &b) {
              return Vector3DistanceSqr(a.position, camP) <
                     Vector3DistanceSqr(b.position, camP);
            });
      }
      pointLightCount_ = static_cast<int>(n);
      for (size_t i = 0; i < n; ++i)
        pointLights_[i] = submittedPointLights_[i];
    }

    const float fc[3] = {atmosphere_.fogColor.r / 255.0f,
                         atmosphere_.fogColor.g / 255.0f,
                         atmosphere_.fogColor.b / 255.0f};
    const float fp[3] = {atmosphere_.fogStart, atmosphere_.fogEnd,
                         atmosphere_.fogDensity};
    SetShaderValue(toonShader_, fogColorLoc_, fc, SHADER_UNIFORM_VEC3);
    SetShaderValue(toonShader_, fogParamsLoc_, fp, SHADER_UNIFORM_VEC3);
    SetShaderValue(toonShader_, ambientFloorLoc_, &atmosphere_.ambientFloor,
                   SHADER_UNIFORM_FLOAT);

    SetShaderValue(toonShader_, pointLightCountLoc_, &pointLightCount_,
                   SHADER_UNIFORM_INT);
    if (pointLightCount_ > 0) {
      float pPos[kMaxPointLights * 3]{};
      float pCol[kMaxPointLights * 3]{};
      float pPar[kMaxPointLights * 2]{};
      for (int i = 0; i < pointLightCount_; ++i) {
        const auto &pl = pointLights_[static_cast<size_t>(i)];
        pPos[i * 3 + 0] = pl.position.x;
        pPos[i * 3 + 1] = pl.position.y;
        pPos[i * 3 + 2] = pl.position.z;
        pCol[i * 3 + 0] = pl.color.r / 255.0f;
        pCol[i * 3 + 1] = pl.color.g / 255.0f;
        pCol[i * 3 + 2] = pl.color.b / 255.0f;
        pPar[i * 2 + 0] = pl.range;
        pPar[i * 2 + 1] = pl.intensity;
      }
      SetShaderValueV(toonShader_, pointLightPosLoc_, pPos, SHADER_UNIFORM_VEC3,
                      pointLightCount_);
      SetShaderValueV(toonShader_, pointLightColorLoc_, pCol,
                      SHADER_UNIFORM_VEC3, pointLightCount_);
      SetShaderValueV(toonShader_, pointLightParamsLoc_, pPar,
                      SHADER_UNIFORM_VEC2, pointLightCount_);
    }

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
