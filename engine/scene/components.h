#pragma once

#include "reflection.h"

#include "raymath.h"

#include <string>

namespace engine {

// Componentes genéricos da engine (nenhuma semântica de gameplay).
struct Transform3D {
  Vector3 position{0.0f, 0.0f, 0.0f};
  Vector3 rotationDeg{0.0f, 0.0f, 0.0f};
  Vector3 scale{1.0f, 1.0f, 1.0f};
};

struct MeshRenderer {
  AssetGuid model{};
  ::Color tint{255, 255, 255, 255};
  bool visible = true;
};

// Vínculo opcional com um asset .prefab (anexado na raiz da subárvore
// instanciada).
struct PrefabInstance {
  AssetGuid prefab{};
};

// Controlador de animação esquelética (glTF/GLB/IQM).
// Se animationSet estiver vazio, usa os clips embutidos no modelo do
// SkinnedMeshRenderer da mesma entidade.
struct Animator {
  AssetGuid animationSet{};
  std::string currentClip;
  float speed = 1.0f;
  bool loop = true;
  bool playing = true;
  float timeSec = 0.0f;
};

// Malha com skinning. Se skeletonSource apontar para outra entidade (ex: roupa
// -> personagem), compartilha a pose dos ossos em tempo real via remapeamento
// por nome. surfaceOffset desloca vértices ao longo da normal na GPU (ex: 0.004
// = 4mm) para eliminar clipping de roupas.
struct SkinnedMeshRenderer {
  AssetGuid model{};
  Entity skeletonSource{};
  ::Color tint{255, 255, 255, 255};
  float surfaceOffset = 0.0f;
  int hiddenMeshMask =
      0; // bitmask: bit i == 1 oculta o submesh i (Body Masking)
  bool visible = true;
};

// Bone Socket: anexa a entidade rigidamente a um osso de targetEntity (armas,
// capacetes, mochilas).
struct BoneAttachment {
  Entity targetEntity{};
  std::string boneName;
  Vector3 offsetPos{0.0f, 0.0f, 0.0f};
  Vector3 offsetRotDeg{0.0f, 0.0f, 0.0f};
  Vector3 offsetScale{1.0f, 1.0f, 1.0f};
};

// Matriz local TRS (convenção raymath: M = S * R * T aplicada a vetores-coluna
// via Vector3Transform).
inline Matrix LocalMatrix(const Transform3D &t) {
  const Matrix s = MatrixScale(t.scale.x, t.scale.y, t.scale.z);
  const Quaternion q =
      QuaternionFromEuler(t.rotationDeg.x * DEG2RAD, t.rotationDeg.y * DEG2RAD,
                          t.rotationDeg.z * DEG2RAD);
  const Matrix r = QuaternionToMatrix(q);
  const Matrix tr = MatrixTranslate(t.position.x, t.position.y, t.position.z);
  return MatrixMultiply(MatrixMultiply(s, r), tr);
}

// Matriz mundo compondo toda a cadeia de ancestrais (zero alocação).
inline Matrix WorldMatrix(const Scene &scene, Entity e) {
  const Transform3D *t = scene.Get<Transform3D>(e);
  Matrix m = t ? LocalMatrix(*t) : MatrixIdentity();
  Entity p = scene.Parent(e);
  int guard = 0;
  while (p.IsValid() && guard++ < 64) {
    if (const Transform3D *pt = scene.Get<Transform3D>(p)) {
      m = MatrixMultiply(m, LocalMatrix(*pt));
    }
    p = scene.Parent(p);
  }
  return m;
}

inline Vector3 WorldPosition(const Scene &scene, Entity e) {
  const Matrix m = WorldMatrix(scene, e);
  return Vector3{m.m12, m.m13, m.m14};
}

inline void RegisterBuiltinComponents(TypeRegistry &reg) {
  reg.Register<Transform3D>("Transform")
      .AddVec3("position", &Transform3D::position)
      .AddVec3("rotationDeg", &Transform3D::rotationDeg)
      .AddVec3("scale", &Transform3D::scale);

  reg.Register<MeshRenderer>("MeshRenderer")
      .AddAsset("model", &MeshRenderer::model)
      .AddColor("tint", &MeshRenderer::tint)
      .AddBool("visible", &MeshRenderer::visible);

  reg.Register<PrefabInstance>("PrefabInstance")
      .AddAsset("prefab", &PrefabInstance::prefab);

  reg.Register<Animator>("Animator")
      .AddAsset("animationSet", &Animator::animationSet)
      .AddString("currentClip", &Animator::currentClip)
      .AddFloat("speed", &Animator::speed, -4.0f, 4.0f)
      .AddBool("loop", &Animator::loop)
      .AddBool("playing", &Animator::playing)
      .AddFloat("timeSec", &Animator::timeSec);

  reg.Register<SkinnedMeshRenderer>("SkinnedMeshRenderer")
      .AddAsset("model", &SkinnedMeshRenderer::model)
      .AddEntityRef("skeletonSource", &SkinnedMeshRenderer::skeletonSource)
      .AddColor("tint", &SkinnedMeshRenderer::tint)
      .AddFloat("surfaceOffset", &SkinnedMeshRenderer::surfaceOffset, -0.05f,
                0.05f)
      .AddInt("hiddenMeshMask", &SkinnedMeshRenderer::hiddenMeshMask)
      .AddBool("visible", &SkinnedMeshRenderer::visible);

  reg.Register<BoneAttachment>("BoneAttachment")
      .AddEntityRef("targetEntity", &BoneAttachment::targetEntity)
      .AddString("boneName", &BoneAttachment::boneName)
      .AddVec3("offsetPos", &BoneAttachment::offsetPos)
      .AddVec3("offsetRotDeg", &BoneAttachment::offsetRotDeg)
      .AddVec3("offsetScale", &BoneAttachment::offsetScale);
}

} // namespace engine