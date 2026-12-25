#pragma once

#include "../core/event_bus.h"
#include "../scene/components.h"

#include "raylib.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace engine {

constexpr int kMaxCollisionLayers = 32;

inline uint32_t CollisionLayerBit(int layer) {
  return (layer >= 0 && layer < kMaxCollisionLayers)
             ? (1u << static_cast<uint32_t>(layer))
             : 0u;
}

// Nomes editáveis das 32 camadas de colisão do projeto.
struct CollisionLayersConfig {
  std::array<std::string, kMaxCollisionLayers> names{};

  CollisionLayersConfig();

  const std::string &NameOf(int layer) const;
  bool Save(const std::filesystem::path &path) const;
  bool Load(const std::filesystem::path &path);
};

// Eventos publicados no EventBus na thread principal ao final de cada passo.
struct CollisionEnterEvent {
  Entity entityA{};
  Entity entityB{};
  Vector3 contactPoint{0.0f, 0.0f, 0.0f};
  Vector3 contactNormal{0.0f, 1.0f, 0.0f};
};

struct CollisionExitEvent {
  Entity entityA{};
  Entity entityB{};
};

struct TriggerEnterEvent {
  Entity triggerEntity{};
  Entity otherEntity{};
};

struct TriggerExitEvent {
  Entity triggerEntity{};
  Entity otherEntity{};
};

struct RaycastHit {
  Entity entity{};
  Vector3 point{0.0f, 0.0f, 0.0f};
  Vector3 normal{0.0f, 1.0f, 0.0f};
  float distance = 0.0f;
};

// PhysicsServer (Low-Level Subsystem):
// Encapsula Jolt Physics via PIMPL (nenhum header do Jolt vaza na API pública).
// Mantém engine/servers/physics_queries.h 100% retrocompatível.
class PhysicsServer {
public:
  using WorldMatrixResolver = std::function<Matrix(Entity)>;
  using MeshModelResolver = std::function<const Model *(AssetGuid)>;

  PhysicsServer();
  ~PhysicsServer();

  PhysicsServer(const PhysicsServer &) = delete;
  PhysicsServer &operator=(const PhysicsServer &) = delete;

  void Init();
  void Shutdown();
  bool IsInitialized() const;

  // Remove todos os corpos/personagens ativos (ex: ao entrar/sair do modo Play
  // ou trocar de cena).
  void ClearWorld();

  // Sincroniza entidades da Scene (RigidBody, Collider, CharacterController),
  // avança a simulação determinística em passo fixo e publica eventos no
  // EventBus.
  void SyncAndStep(Scene &scene, float fixedDt, EventBus &events,
                   const WorldMatrixResolver &worldResolver = nullptr,
                   const MeshModelResolver &meshResolver = nullptr);

  // Raycast 3D filtrado por bitmask de camadas (32-bit).
  bool Raycast(Vector3 origin, Vector3 direction, float maxDistance,
               RaycastHit &outHit, uint32_t layerMask = 0xFFFFFFFFu) const;

  // Consultas espaciais de sobreposição (sem alocação dinâmica, ideais para
  // explosões, áreas de gravidade e arcos de corte corpo-a-corpo).
  size_t OverlapSphere(Vector3 center, float radius, Entity *outEntities,
                       size_t maxResults,
                       uint32_t layerMask = 0xFFFFFFFFu) const;
  size_t OverlapBox(Vector3 center, Vector3 halfExtents, Quaternion rotation,
                    Entity *outEntities, size_t maxResults,
                    uint32_t layerMask = 0xFFFFFFFFu) const;

  // Controle dinâmico em runtime sobre corpos rígidos.
  void AddImpulse(Entity e, Vector3 impulse);
  void SetLinearVelocity(Entity e, Vector3 velocity);
  Vector3 GetLinearVelocity(Entity e) const;
  void SetGravityFactor(Entity e, float factor);

  void SetGravity(Vector3 gravity);
  Vector3 GetGravity() const;

  CollisionLayersConfig &Layers() { return layers_; }
  const CollisionLayersConfig &Layers() const { return layers_; }

  size_t ActiveBodyCount() const;
  size_t ActiveCharacterCount() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  CollisionLayersConfig layers_{};
};

} // namespace engine
