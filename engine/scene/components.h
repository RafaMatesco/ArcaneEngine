#pragma once

#include "reflection.h"

#include "raymath.h"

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
}

} // namespace engine
