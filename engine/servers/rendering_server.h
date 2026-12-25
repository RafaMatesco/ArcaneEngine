#pragma once

#include "asset_manager.h"
#include "debug_draw.h"
#include "raylib.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine {

struct RigTag {};
using RigHandle = Handle<RigTag>;

struct RigClipMapping {
  uint8_t slot = 0;
  const char *primaryName = nullptr;
  const char *fallbackName = nullptr;
};

struct RigLoadDesc {
  const char *modelPath = nullptr;
  AnimationSetHandle primaryAnimSet{};
  AnimationSetHandle fallbackAnimSet{};
  const RigClipMapping *clips = nullptr;
  size_t clipCount = 0;
  bool clipBelowHeight = false;
  float minVertexY = 1.42f;
};

struct OcclusionMaskParams {
  float maxInsideDist = 0.085f;   // 8.5 cm para dentro da roupa (botas/capuz/saia)
  float maxOutsideDist = 0.045f;  // 4.5 cm para fora (pele atravessando em bind-pose)
  float maxTangentDist = 0.0085f; // 8.5 mm tangencial (preserva golas e punhos)
  float minNormalDot = 0.05f;     // alinhamento mínimo de normais
  int minCoveredVerts = 2;        // oculta triângulo se >= N vértices cobertos
};

struct OccluderInput {
  const Model *model = nullptr;
  uint32_t hiddenMeshMask = 0;
};

struct ModelOcclusionMask {
  struct SubmeshEbo {
    unsigned int eboId = 0;
    int triangleCount = 0;
    bool masked = false;
  };
  std::vector<SubmeshEbo> submeshes;
  bool IsActive() const { return !submeshes.empty(); }
};

struct StaticMeshCmd {
  ModelHandle model{};
  Vector3 position{0.0f, 0.0f, 0.0f};
  Vector3 rotationAxis{0.0f, 1.0f, 0.0f};
  float rotationDeg = 0.0f;
  Vector3 scale{1.0f, 1.0f, 1.0f};
  Color tint{255, 255, 255, 255};
  float surfaceOffset = 0.0f;
  uint32_t hiddenMeshMask = 0;
  const ModelOcclusionMask *occlusionMask = nullptr;
  float cullRadius = 3.0f;
  float maxDrawDist = 160.0f;
};

struct SkinnedActorCmd {
  RigHandle bodyRig{};
  RigHandle headRig{};
  RigHandle hairRig{};
  ModelHandle weaponModel{};
  float weaponScale = 0.54f;

  Vector3 position{0.0f, 0.0f, 0.0f};
  float yawDeg = 0.0f;
  float scale = 1.0f;
  Color bodyTint{255, 255, 255, 255};

  uint8_t clipSlot = 0;
  bool useNormalizedClipProgress = false;
  float clipProgress01 = 0.0f;
  float animPhaseFrames = 0.0f;
  bool hideHeadSubmeshes = false;

  float cullRadius = 2.4f;
  float maxDrawDist = 98.0f;
};

struct VfxOrbCmd {
  Vector3 position{};
  float radius = 0.2f;
  Color outerColor{255, 255, 255, 255};
  Color coreColor{255, 255, 255, 200};
  float coreScale = 0.5f;
};

struct AtmosphereConfig {
  Color fogColor{158, 199, 235, 255};
  float fogStart = 85.0f;
  float fogEnd = 210.0f;
  float fogDensity = 0.55f;
  float ambientFloor = 0.18f;
};

struct VfxRingCmd {
  Vector3 center{};
  float radius = 1.0f;
  Color color{255, 255, 255, 255};
  int segments = 24;
};

struct VfxBeamCmd {
  Vector3 start{};
  Vector3 end{};
  float radius = 0.08f;
  Color color{255, 255, 255, 255};
};

struct VfxBoxCmd {
  Vector3 center{};
  Vector3 size{1.0f, 1.0f, 1.0f};
  Color color{255, 255, 255, 255};
  bool wireOnly = false;
};

struct VfxWireCylinderCmd {
  Vector3 position{};
  float radiusTop = 1.0f;
  float radiusBottom = 1.0f;
  float height = 0.15f;
  int slices = 16;
  Color color{255, 255, 255, 255};
};

struct RenderStats {
  uint32_t submittedStatic = 0;
  uint32_t visibleStatic = 0;
  uint32_t culledByFrustum = 0;
  uint32_t visibleActors = 0;
  uint32_t skinningUpdates = 0;
  uint32_t vfxPrimitives = 0;
};

// Frustum geométrico de 6 planos para culling rápido de esferas delimitadoras
// em O(1).
struct ViewFrustum {
  Vector3 origin{};
  Vector3 forward{0.0f, 0.0f, -1.0f};
  Vector3 right{1.0f, 0.0f, 0.0f};
  Vector3 up{0.0f, 1.0f, 0.0f};
  float nearPlane = 0.05f;
  float farPlane = 300.0f;
  float tanHalfFovY = 1.0f;
  float secHalfFovY = 1.4142f;
  float tanHalfFovX = 1.0f;
  float secHalfFovX = 1.4142f;

  static ViewFrustum FromCamera(const Camera3D &cam, float aspect,
                                float nearZ = 0.05f, float farZ = 300.0f);
  bool ContainsSphere(const Vector3 &center, float radius, float maxDist) const;
};

// RenderingServer (Low-Level Subsystem):
// 100% agnóstico a classes de gameplay (Player, Enemy, Vault, MagicSystem).
// Executa Frustum Culling, ordenação por ModelHandle/RigHandle e pipeline de
// Render Passes explícitos:
//   Pass 1: OpaqueSceneryPass (ordenado por ModelHandle)
//   Pass 2: SkinnedActorsPass (ordenado por RigHandle + cache de pose no frame)
//   Pass 3: TranslucentMeshPass (ordenado back-to-front)
//   Pass 4: UnlitVfxPass (projéteis, partículas, ondas e marcadores 3D)
struct DirectionalLightData {
  Vector3 direction{0.52f, 0.86f, 0.42f};
  Color color{255, 250, 240, 255};
  float intensity = 1.0f;
};

struct PointLightData {
  Vector3 position{0.0f, 0.0f, 0.0f};
  Color color{255, 240, 210, 255};
  float range = 12.0f;
  float intensity = 1.0f;
};

class RenderingServer {
public:
  static constexpr size_t kMaxRigClips = 8;
  static constexpr int kMaxPointLights = 8;

  RenderingServer() = default;
  ~RenderingServer() { Shutdown(); }

  RenderingServer(const RenderingServer &) = delete;
  RenderingServer &operator=(const RenderingServer &) = delete;

  void Init(AssetManager &assets);
  void Shutdown();

  // Carrega um modelo 3D estático via AssetManager, gera mipmaps trilineares e
  // vincula o Toon Shader.
  ModelHandle LoadStaticModel(const char *modelPath);

  // Carrega um esqueleto animado com remapeamento de ossos e detecção
  // automática de cabeça/mão.
  RigHandle LoadRig(const RigLoadDesc &desc);

  // Configura iluminação dinâmica do frame (Direcional + até 8 Point Lights).
  void SetDirectionalLight(const DirectionalLightData &light);
  void SetPointLights(const PointLightData *lights, int count);
  // Submete uma luz pontual dinâmica para este frame (culling automático para
  // as 8 mais próximas da câmera, sem alocações).
  void SubmitPointLight(const PointLightData &light);
  void ResetDefaultLights();

  // Configura atmosfera (neblina noturna/diurna e piso ambiente).
  void SetAtmosphere(const AtmosphereConfig &atm);
  const AtmosphereConfig &GetAtmosphere() const { return atmosphere_; }

  // Bloom pós-processamento opcional (para cenas dark + magias emissivas).
  void SetBloomEnabled(bool enabled, float threshold = 0.72f,
                       float intensity = 0.65f);
  bool IsBloomEnabled() const { return bloomEnabled_; }
  void BeginPostProcess(int width, int height);
  void EndPostProcess();

  // Inicia a coleta de comandos para o frame 3D atual.
  void BeginScene(const Camera3D &camera, Color skyClearColor,
                  int viewportWidth, int viewportHeight);

  // Submissão de comandos desacoplados (filtrados imediatamente pelo
  // ViewFrustum).
  void SubmitStaticMesh(const StaticMeshCmd &cmd);
  void SubmitTranslucentMesh(const StaticMeshCmd &cmd);
  void SubmitSkinnedActor(const SkinnedActorCmd &cmd);
  void SubmitVfxOrb(const VfxOrbCmd &cmd);
  void SubmitVfxParticle(const Vector3 &position, float radius, Color color);
  void SubmitVfxWireCylinder(const VfxWireCylinderCmd &cmd);
  void SubmitVfxRing(const VfxRingCmd &cmd);
  void SubmitVfxBeam(const VfxBeamCmd &cmd);
  void SubmitVfxBox(const VfxBoxCmd &cmd);

  // Executa todos os passes 3D ordenados (do ClearBackground até EndMode3D).
  void ExecuteScenePasses();

  const RenderStats &GetLastFrameStats() const { return lastStats_; }

  // Primitivas de debug (wireframe, 1 frame). Desabilitado por padrão.
  DebugDraw &Debug() { return debug_; }

  // Remapeia um ModelAnimation para os ossos de outro Model (matching por nome,
  // case-insensitive).
  static bool RemapAnimationToModel(const Model &model,
                                    const ModelAnimation &src,
                                    ModelAnimation &dst);
  static void UnloadRemappedAnimation(ModelAnimation &anim);

  // Atualiza skinning CPU (posições + normais) sem corromper normais com a
  // translação dos ossos (corrige bug do UpdateModelAnimation do raylib 5.5).
  // Zero alocações no hot path.
  static void UpdateSkinnedModel(Model &model, const ModelAnimation &anim,
                                 int frame);

  // Calcula índices filtrados (CPU/headless) ocultando triângulos do baseModel
  // cobertos pelas malhas de occluders em bind-pose.
  static void ComputeOcclusionMaskIndices(
      const Model &baseModel, const OccluderInput *occluders,
      size_t occluderCount, const OcclusionMaskParams &params,
      std::vector<std::vector<unsigned short>> &outIndices,
      std::vector<bool> &outSubmeshMasked);

  // Constrói e libera os EBOs de GPU para oclusão granular de triângulos.
  static ModelOcclusionMask BuildOcclusionMaskGPU(
      const Model &baseModel, const OccluderInput *occluders,
      size_t occluderCount, const OcclusionMaskParams &params = {});
  static void UnloadOcclusionMaskGPU(ModelOcclusionMask &mask);

private:
  struct SkinnedRigResource {
    ModelHandle modelHandle{};
    Model *model = nullptr;
    std::array<ModelAnimation, kMaxRigClips> clips{};
    std::array<bool, kMaxRigClips> hasClip{};
    std::vector<bool> hideIn1P;
    int handSlotBoneIdx = -1;
    uint32_t lastAnimatedClip = 0xFFFFFFFFu;
    int lastAnimatedFrame = -1;
    bool alive = false;
  };

  struct QueuedTranslucentMesh {
    StaticMeshCmd cmd{};
    float distSq = 0.0f;
  };

  struct QueuedParticle {
    Vector3 position{};
    float radius = 0.1f;
    Color color{255, 255, 255, 255};
  };

  void PrepareModelMaterials(ModelHandle handle, Model &m);
  SkinnedRigResource *GetRig(RigHandle h);
  void AnimateRigIfNeeded(SkinnedRigResource &rig, size_t clipIdx, int frame);

  void ExecuteOpaqueSceneryPass();
  void ExecuteSkinnedActorsPass();
  void ExecuteTranslucentMeshPass();
  void ExecuteUnlitVfxPass();

  AssetManager *assets_ = nullptr;
  ShaderHandle toonShaderHandle_{};
  Shader toonShader_{};
  int viewPosLoc_ = -1;
  int lightDirLoc_ = -1;
  int dirLightColorLoc_ = -1;
  int dirLightIntensityLoc_ = -1;
  int pointLightCountLoc_ = -1;
  int pointLightPosLoc_ = -1;
  int pointLightColorLoc_ = -1;
  int pointLightParamsLoc_ = -1;
  int fogColorLoc_ = -1;
  int fogParamsLoc_ = -1;
  int ambientFloorLoc_ = -1;
  int ignoreVColLoc_ = -1;
  int surfaceOffsetLoc_ = -1;
  bool shaderReady_ = false;
  bool initialized_ = false;

  DirectionalLightData dirLight_{};
  std::array<PointLightData, kMaxPointLights> pointLights_{};
  std::vector<PointLightData> submittedPointLights_;
  int pointLightCount_ = 0;
  AtmosphereConfig atmosphere_{};

  bool bloomEnabled_ = false;
  float bloomThreshold_ = 0.72f;
  float bloomIntensity_ = 0.65f;
  ShaderHandle bloomShaderHandle_{};
  Shader bloomShader_{};
  int bloomThresholdLoc_ = -1;
  int bloomIntensityLoc_ = -1;
  int bloomTexelLoc_ = -1;
  RenderTexture2D postRt_{};
  int postW_ = 0;
  int postH_ = 0;
  bool postActive_ = false;

  std::vector<SkinnedRigResource> rigs_;
  uint32_t rigGeneration_ = 1;

  Camera3D activeCamera_{};
  ViewFrustum frustum_{};
  Color clearColor_{148, 194, 236, 255};

  std::vector<StaticMeshCmd> opaqueQueue_;
  std::vector<QueuedTranslucentMesh> translucentQueue_;
  std::vector<SkinnedActorCmd> skinnedQueue_;
  std::vector<VfxOrbCmd> vfxOrbQueue_;
  std::vector<QueuedParticle> vfxParticleQueue_;
  std::vector<VfxWireCylinderCmd> vfxCylinderQueue_;
  std::vector<VfxRingCmd> vfxRingQueue_;
  std::vector<VfxBeamCmd> vfxBeamQueue_;
  std::vector<VfxBoxCmd> vfxBoxQueue_;

  DebugDraw debug_{};
  RenderStats currentStats_{};
  RenderStats lastStats_{};
};

} // namespace engine
