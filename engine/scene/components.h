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
// = 4mm) para eliminar clipping de roupas. autoMaskCovered oculta em bind-pose
// triângulos cobertos por roupas vinculadas a este esqueleto.
struct SkinnedMeshRenderer {
  AssetGuid model{};
  Entity skeletonSource{};
  ::Color tint{255, 255, 255, 255};
  float surfaceOffset = 0.0f;
  int hiddenMeshMask =
      0; // bitmask: bit i == 1 oculta o submesh i (Body Masking)
  bool autoMaskCovered = true;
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

// Tipos físicos (armazenados como int para reflexão/serialização direta).
enum class BodyType : int { Static = 0, Kinematic = 1, Dynamic = 2 };
enum class ColliderShape : int { Box = 0, Sphere = 1, Capsule = 2, Mesh = 3 };
enum class ColliderRole : int { Solid = 0, Hitbox = 1, Hurtbox = 2 };

// Corpo rígido 3D simulado pelo PhysicsServer (Jolt Physics).
struct RigidBody {
  int bodyType = static_cast<int>(BodyType::Dynamic);
  float mass = 1.0f;
  float gravityScale = 1.0f;
  float linearDamping = 0.05f;
  float angularDamping = 0.05f;
  bool lockRotX = false;
  bool lockRotY = false;
  bool lockRotZ = false;
};

// Volume de colisão ou sensor (trigger/hitbox/hurtbox) com filtragem 32-bit.
struct Collider {
  int shape = static_cast<int>(ColliderShape::Box);
  Vector3 size{1.0f, 1.0f, 1.0f}; // Box: largura, altura, profundidade
  float radius = 0.5f;            // Sphere / Capsule: raio
  float height = 1.8f;            // Capsule: altura total (ponta a ponta)
  Vector3 offset{0.0f, 0.0f, 0.0f};
  bool isTrigger = false;
  int role = static_cast<int>(ColliderRole::Solid); // 0=Solid, 1=Hitbox, 2=Hurtbox
  int layer = 0;                                    // índice [0..31]
  int mask = -1;                                    // bitmask 32-bit (-1 = todas)
};

// Cápsula cinemática com gravidade, detecção de chão, subida de degraus e
// limite de rampa (Jolt CharacterVirtual).
struct CharacterController {
  float radius = 0.35f;
  float height = 1.75f;
  float stepHeight = 0.35f;
  float maxSlopeDeg = 45.0f;
  float gravity = -19.62f;
  int layer = 2; // camada padrão Character
  int mask = -1; // bitmask 32-bit
  Vector3 desiredVelocity{0.0f, 0.0f, 0.0f}; // intenção de movimento (m/s)
  bool grounded = false;                     // atualizado pelo PhysicsServer
};

// Veículo terrestre genérico com suspensão por raycast e controle arcade-tático.
struct VehicleComponent {
  float maxSpeed = 24.0f;
  float acceleration = 18.0f;
  float brakeForce = 32.0f;
  float turnSpeedDeg = 115.0f;
  float suspensionHeight = 0.65f;
  float gravityScale = 1.0f;
  float throttleInput = 0.0f; // [-1..1]
  float steerInput = 0.0f;    // [-1..1]
  bool handbrake = false;
  float currentSpeed = 0.0f; // saída (m/s)
  bool grounded = false;     // saída
};

// Câmera de jogo. No modo Play, o Viewport alterna para a câmera marcada como
// isMain.
struct CameraComponent {
  float fovy = 60.0f;
  bool isMain = true;
  float nearClip = 0.05f;
  float farClip = 300.0f;
};

// Fonte de áudio ligada ao AudioServer (suporta atenuação espacial 3D).
struct AudioSource {
  AssetGuid clip{};
  bool playOnStart = false;
  bool loop = false;
  float volume = 1.0f;
  float pitch = 1.0f;
  bool spatial = true;
  float minDistance = 2.0f;
  float maxDistance = 25.0f;
};

// Ouvinte de áudio (posição de referência para atenuação espacial).
struct AudioListener {
  bool active = true;
  float gain = 1.0f;
};

enum class LightType : int { Directional = 0, Point = 1 };

// Luz de cena (Direcional ou Pontual) aplicada aos uniforms do RenderingServer.
struct LightComponent {
  int type = static_cast<int>(LightType::Directional);
  ::Color color{255, 248, 235, 255};
  float intensity = 1.0f;
  float range = 12.0f; // alcance efetivo para Point Light
  bool enabled = true;
};

// Vincula um comportamento C++ registrado no BehaviorRegistry à entidade.
struct BehaviorComponent {
  std::string behaviorName;
  bool enabled = true;
};

// UI In-Game (HUD) — totalmente separada do ImGui do Editor.
struct UICanvas {
  bool enabled = true;
  int sortOrder = 0;
};

struct UIPanel {
  float x = 20.0f;
  float y = 20.0f;
  float width = 220.0f;
  float height = 80.0f;
  ::Color backgroundColor{20, 22, 28, 200};
  ::Color borderColor{90, 100, 120, 255};
  float borderThickness = 2.0f;
  bool visible = true;
};

struct UIText {
  std::string text = "Texto HUD";
  float x = 32.0f;
  float y = 32.0f;
  int fontSize = 20;
  ::Color color{245, 245, 250, 255};
  bool visible = true;
};

struct UIBar {
  float x = 32.0f;
  float y = 64.0f;
  float width = 196.0f;
  float height = 18.0f;
  float value = 75.0f;
  float maxValue = 100.0f;
  ::Color fillColor{70, 200, 105, 255};
  ::Color backgroundColor{35, 38, 46, 230};
  ::Color borderColor{110, 120, 140, 255};
  bool visible = true;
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
      .AddBool("autoMaskCovered", &SkinnedMeshRenderer::autoMaskCovered)
      .AddBool("visible", &SkinnedMeshRenderer::visible);

  reg.Register<BoneAttachment>("BoneAttachment")
      .AddEntityRef("targetEntity", &BoneAttachment::targetEntity)
      .AddString("boneName", &BoneAttachment::boneName)
      .AddVec3("offsetPos", &BoneAttachment::offsetPos)
      .AddVec3("offsetRotDeg", &BoneAttachment::offsetRotDeg)
      .AddVec3("offsetScale", &BoneAttachment::offsetScale);

  reg.Register<RigidBody>("RigidBody")
      .AddInt("bodyType", &RigidBody::bodyType, 0, 2)
      .AddFloat("mass", &RigidBody::mass, 0.01f, 10000.0f)
      .AddFloat("gravityScale", &RigidBody::gravityScale, -5.0f, 5.0f)
      .AddFloat("linearDamping", &RigidBody::linearDamping, 0.0f, 10.0f)
      .AddFloat("angularDamping", &RigidBody::angularDamping, 0.0f, 10.0f)
      .AddBool("lockRotX", &RigidBody::lockRotX)
      .AddBool("lockRotY", &RigidBody::lockRotY)
      .AddBool("lockRotZ", &RigidBody::lockRotZ);

  reg.Register<Collider>("Collider")
      .AddInt("shape", &Collider::shape, 0, 3)
      .AddVec3("size", &Collider::size)
      .AddFloat("radius", &Collider::radius, 0.01f, 100.0f)
      .AddFloat("height", &Collider::height, 0.05f, 100.0f)
      .AddVec3("offset", &Collider::offset)
      .AddBool("isTrigger", &Collider::isTrigger)
      .AddInt("role", &Collider::role, 0, 2)
      .AddInt("layer", &Collider::layer, 0, 31)
      .AddInt("mask", &Collider::mask);

  reg.Register<CharacterController>("CharacterController")
      .AddFloat("radius", &CharacterController::radius, 0.05f, 10.0f)
      .AddFloat("height", &CharacterController::height, 0.2f, 20.0f)
      .AddFloat("stepHeight", &CharacterController::stepHeight, 0.0f, 2.0f)
      .AddFloat("maxSlopeDeg", &CharacterController::maxSlopeDeg, 0.0f, 89.0f)
      .AddFloat("gravity", &CharacterController::gravity, -100.0f, 100.0f)
      .AddInt("layer", &CharacterController::layer, 0, 31)
      .AddInt("mask", &CharacterController::mask)
      .AddVec3("desiredVelocity", &CharacterController::desiredVelocity)
      .AddBool("grounded", &CharacterController::grounded);

  reg.Register<VehicleComponent>("VehicleComponent")
      .AddFloat("maxSpeed", &VehicleComponent::maxSpeed, 1.0f, 100.0f)
      .AddFloat("acceleration", &VehicleComponent::acceleration, 1.0f, 100.0f)
      .AddFloat("brakeForce", &VehicleComponent::brakeForce, 1.0f, 150.0f)
      .AddFloat("turnSpeedDeg", &VehicleComponent::turnSpeedDeg, 10.0f, 360.0f)
      .AddFloat("suspensionHeight", &VehicleComponent::suspensionHeight, 0.1f,
                3.0f)
      .AddFloat("gravityScale", &VehicleComponent::gravityScale, 0.0f, 10.0f)
      .AddBool("grounded", &VehicleComponent::grounded);

  reg.Register<CameraComponent>("CameraComponent")
      .AddFloat("fovy", &CameraComponent::fovy, 15.0f, 130.0f)
      .AddBool("isMain", &CameraComponent::isMain)
      .AddFloat("nearClip", &CameraComponent::nearClip, 0.01f, 10.0f)
      .AddFloat("farClip", &CameraComponent::farClip, 10.0f, 5000.0f);

  reg.Register<AudioSource>("AudioSource")
      .AddAsset("clip", &AudioSource::clip)
      .AddBool("playOnStart", &AudioSource::playOnStart)
      .AddBool("loop", &AudioSource::loop)
      .AddFloat("volume", &AudioSource::volume, 0.0f, 2.0f)
      .AddFloat("pitch", &AudioSource::pitch, 0.25f, 3.0f)
      .AddBool("spatial", &AudioSource::spatial)
      .AddFloat("minDistance", &AudioSource::minDistance, 0.1f, 200.0f)
      .AddFloat("maxDistance", &AudioSource::maxDistance, 0.5f, 500.0f);

  reg.Register<AudioListener>("AudioListener")
      .AddBool("active", &AudioListener::active)
      .AddFloat("gain", &AudioListener::gain, 0.0f, 2.0f);

  reg.Register<LightComponent>("LightComponent")
      .AddInt("type", &LightComponent::type, 0, 1)
      .AddColor("color", &LightComponent::color)
      .AddFloat("intensity", &LightComponent::intensity, 0.0f, 10.0f)
      .AddFloat("range", &LightComponent::range, 0.5f, 200.0f)
      .AddBool("enabled", &LightComponent::enabled);

  reg.Register<BehaviorComponent>("BehaviorComponent")
      .AddString("behaviorName", &BehaviorComponent::behaviorName)
      .AddBool("enabled", &BehaviorComponent::enabled);

  reg.Register<UICanvas>("UICanvas")
      .AddBool("enabled", &UICanvas::enabled)
      .AddInt("sortOrder", &UICanvas::sortOrder, -100, 100);

  reg.Register<UIPanel>("UIPanel")
      .AddFloat("x", &UIPanel::x)
      .AddFloat("y", &UIPanel::y)
      .AddFloat("width", &UIPanel::width, 1.0f, 4096.0f)
      .AddFloat("height", &UIPanel::height, 1.0f, 4096.0f)
      .AddColor("backgroundColor", &UIPanel::backgroundColor)
      .AddColor("borderColor", &UIPanel::borderColor)
      .AddFloat("borderThickness", &UIPanel::borderThickness, 0.0f, 16.0f)
      .AddBool("visible", &UIPanel::visible);

  reg.Register<UIText>("UIText")
      .AddString("text", &UIText::text)
      .AddFloat("x", &UIText::x)
      .AddFloat("y", &UIText::y)
      .AddInt("fontSize", &UIText::fontSize, 8, 128)
      .AddColor("color", &UIText::color)
      .AddBool("visible", &UIText::visible);

  reg.Register<UIBar>("UIBar")
      .AddFloat("x", &UIBar::x)
      .AddFloat("y", &UIBar::y)
      .AddFloat("width", &UIBar::width, 4.0f, 4096.0f)
      .AddFloat("height", &UIBar::height, 2.0f, 512.0f)
      .AddFloat("value", &UIBar::value, 0.0f, 100000.0f)
      .AddFloat("maxValue", &UIBar::maxValue, 0.001f, 100000.0f)
      .AddColor("fillColor", &UIBar::fillColor)
      .AddColor("backgroundColor", &UIBar::backgroundColor)
      .AddColor("borderColor", &UIBar::borderColor)
      .AddBool("visible", &UIBar::visible);
}

} // namespace engine