#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include "physics_server.h"

#include "../platform/file_io.h"
#include "raymath.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine {

// ------------------------------------------------------------------
// CollisionLayersConfig

CollisionLayersConfig::CollisionLayersConfig() {
  for (int i = 0; i < kMaxCollisionLayers; ++i) {
    names[static_cast<size_t>(i)] = "Layer " + std::to_string(i);
  }
  names[0] = "Default";
  names[1] = "World";
  names[2] = "Character";
  names[3] = "Hitbox";
  names[4] = "Hurtbox";
  names[5] = "Projectile";
  names[6] = "Trigger";
}

const std::string &CollisionLayersConfig::NameOf(int layer) const {
  static const std::string kInvalid = "Invalid";
  if (layer < 0 || layer >= kMaxCollisionLayers)
    return kInvalid;
  return names[static_cast<size_t>(layer)];
}

bool CollisionLayersConfig::Save(const std::filesystem::path &path) const {
  nlohmann::json j = nlohmann::json::array();
  for (const auto &n : names)
    j.push_back(n);
  return WriteFileAtomic(path, j.dump(2));
}

bool CollisionLayersConfig::Load(const std::filesystem::path &path) {
  std::string text;
  if (!ReadFileToString(path, text))
    return false;
  nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
  if (!j.is_array())
    return false;
  for (size_t i = 0; i < std::min(j.size(), names.size()); ++i) {
    if (j[i].is_string()) {
      const std::string s = j[i].get<std::string>();
      if (!s.empty())
        names[i] = s;
    }
  }
  return true;
}

// ------------------------------------------------------------------
// Jolt Global Lifecycle (ref-counted, thread-safe)

namespace {

std::mutex g_joltGlobalMutex;
int g_joltRefCount = 0;

void JoltTraceStub(const char *, ...) {}

#ifdef JPH_ENABLE_ASSERTS
bool JoltAssertFailedStub(const char *, const char *, const char *,
                          JPH::uint) {
  return false;
}
#endif

void AcquireJoltGlobal() {
  std::lock_guard<std::mutex> lock(g_joltGlobalMutex);
  if (g_joltRefCount == 0) {
    JPH::RegisterDefaultAllocator();
    JPH::Trace = JoltTraceStub;
#ifdef JPH_ENABLE_ASSERTS
    JPH::AssertFailed = JoltAssertFailedStub;
#endif
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
  }
  ++g_joltRefCount;
}

void ReleaseJoltGlobal() {
  std::lock_guard<std::mutex> lock(g_joltGlobalMutex);
  if (--g_joltRefCount == 0) {
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
  }
}

// Camadas Jolt:
// 0..31  -> corpos estáticos (BroadPhase NON_MOVING)
// 32..63 -> corpos dinâmicos/cinemáticos/triggers (BroadPhase MOVING)
constexpr JPH::ObjectLayer kNumJoltObjectLayers = 64;

inline JPH::ObjectLayer MakeJoltObjectLayer(int userLayer, bool moving) {
  const int clamped = std::clamp(userLayer, 0, kMaxCollisionLayers - 1);
  return static_cast<JPH::ObjectLayer>(clamped + (moving ? 32 : 0));
}

inline int ExtractUserLayer(JPH::ObjectLayer objLayer) {
  return static_cast<int>(objLayer % 32);
}

namespace BroadPhaseLayers {
static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
static constexpr JPH::BroadPhaseLayer MOVING(1);
static constexpr JPH::uint NUM_LAYERS(2);
} // namespace BroadPhaseLayers

class ArcaneBPLayerInterface final : public JPH::BroadPhaseLayerInterface {
public:
  JPH::uint GetNumBroadPhaseLayers() const override {
    return BroadPhaseLayers::NUM_LAYERS;
  }
  JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override {
    return (inLayer < 32) ? BroadPhaseLayers::NON_MOVING
                          : BroadPhaseLayers::MOVING;
  }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
  const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override {
    return (inLayer == BroadPhaseLayers::NON_MOVING) ? "NON_MOVING" : "MOVING";
  }
#endif
};

class ArcaneObjectVsBroadPhaseFilter final
    : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
  bool ShouldCollide(JPH::ObjectLayer inLayer1,
                     JPH::BroadPhaseLayer inLayer2) const override {
    // Estáticos não colidem com estáticos
    if (inLayer1 < 32)
      return inLayer2 == BroadPhaseLayers::MOVING;
    return true;
  }
};

class ArcaneObjectLayerPairFilter final : public JPH::ObjectLayerPairFilter {
public:
  bool ShouldCollide(JPH::ObjectLayer inObject1,
                     JPH::ObjectLayer inObject2) const override {
    if (inObject1 < 32 && inObject2 < 32)
      return false;
    return true;
  }
};

// Filtro de camada 32-bit para raycast e CharacterVirtual.
class MaskObjectLayerFilter final : public JPH::ObjectLayerFilter {
public:
  explicit MaskObjectLayerFilter(uint32_t mask) : mask_(mask) {}
  bool ShouldCollide(JPH::ObjectLayer inLayer) const override {
    return (mask_ & CollisionLayerBit(ExtractUserLayer(inLayer))) != 0;
  }

private:
  uint32_t mask_;
};

class MaskBroadPhaseFilter final : public JPH::BroadPhaseLayerFilter {
public:
  bool ShouldCollide(JPH::BroadPhaseLayer) const override { return true; }
};

inline uint64_t EntityKey(Entity e) {
  return (static_cast<uint64_t>(e.generation) << 32) |
         static_cast<uint64_t>(e.index);
}

inline JPH::Vec3 ToJolt(Vector3 v) { return JPH::Vec3(v.x, v.y, v.z); }
inline Vector3 FromJolt(JPH::Vec3 v) { return Vector3{v.GetX(), v.GetY(), v.GetZ()}; }
inline JPH::Quat ToJolt(Quaternion q) {
  return JPH::Quat(q.x, q.y, q.z, q.w).Normalized();
}
inline Quaternion FromJolt(JPH::Quat q) {
  return Quaternion{q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
}

void DecomposeMatrixSimple(const Matrix &m, Vector3 &outPos, Quaternion &outRot,
                           Vector3 &outScale) {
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
  outRot = QuaternionNormalize(QuaternionFromMatrix(rot));
}

Vector3 QuatToEulerDeg(Quaternion q) {
  const Vector3 e = QuaternionToEuler(q);
  return Vector3{e.x * RAD2DEG, e.y * RAD2DEG, e.z * RAD2DEG};
}

} // namespace

// ------------------------------------------------------------------
// PhysicsServer::Impl

struct PhysicsServer::Impl {
  struct BodyMeta {
    Entity entity{};
    int layer = 0;
    uint32_t mask = 0xFFFFFFFFu;
    bool isTrigger = false;
    bool isDynamic = false;
    uint64_t configHash = 0;
    JPH::BodyID bodyId{};
  };

  struct CharacterEntry {
    Entity entity{};
    JPH::Ref<JPH::CharacterVirtual> character;
    Vector3 verticalVel{0.0f, 0.0f, 0.0f};
    uint64_t configHash = 0;
  };

  struct VehicleRuntime {
    float verticalVel = 0.0f;
  };

  struct QueuedContact {
    enum class Kind : uint8_t {
      CollisionEnter,
      CollisionExit,
      TriggerEnter,
      TriggerExit
    };
    Kind kind;
    Entity a;
    Entity b;
    Vector3 point;
    Vector3 normal;
  };

  // ContactListener thread-safe: filtra por CollisionLayer/Mask 32-bit e
  // enfileira eventos para disparo na thread principal.
  class ArcaneContactListener final : public JPH::ContactListener {
  public:
    explicit ArcaneContactListener(Impl &owner) : owner_(owner) {}

    JPH::ValidateResult
    OnContactValidate(const JPH::Body &inBody1, const JPH::Body &inBody2,
                      JPH::RVec3Arg,
                      const JPH::CollideShapeResult &) override {
      std::lock_guard<std::mutex> lock(owner_.metaMutex);
      auto it1 = owner_.bodyIdToMeta.find(inBody1.GetID().GetIndexAndSequenceNumber());
      auto it2 = owner_.bodyIdToMeta.find(inBody2.GetID().GetIndexAndSequenceNumber());
      if (it1 == owner_.bodyIdToMeta.end() || it2 == owner_.bodyIdToMeta.end())
        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;

      const BodyMeta &m1 = it1->second;
      const BodyMeta &m2 = it2->second;
      if (m1.entity == m2.entity)
        return JPH::ValidateResult::RejectAllContactsForThisBodyPair;

      const bool aHitsB = (m1.mask & CollisionLayerBit(m2.layer)) != 0;
      const bool bHitsA = (m2.mask & CollisionLayerBit(m1.layer)) != 0;
      if (!aHitsB || !bHitsA)
        return JPH::ValidateResult::RejectAllContactsForThisBodyPair;

      return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

    void OnContactAdded(const JPH::Body &inBody1, const JPH::Body &inBody2,
                        const JPH::ContactManifold &inManifold,
                        JPH::ContactSettings &) override {
      BodyMeta m1{}, m2{};
      {
        std::lock_guard<std::mutex> lock(owner_.metaMutex);
        auto it1 = owner_.bodyIdToMeta.find(inBody1.GetID().GetIndexAndSequenceNumber());
        auto it2 = owner_.bodyIdToMeta.find(inBody2.GetID().GetIndexAndSequenceNumber());
        if (it1 == owner_.bodyIdToMeta.end() || it2 == owner_.bodyIdToMeta.end())
          return;
        m1 = it1->second;
        m2 = it2->second;
      }

      const Vector3 pt =
          (inManifold.mRelativeContactPointsOn1.size() > 0)
              ? FromJolt(inManifold.GetWorldSpaceContactPointOn1(0))
              : Vector3{0.0f, 0.0f, 0.0f};
      const Vector3 n = FromJolt(inManifold.mWorldSpaceNormal);

      std::lock_guard<std::mutex> qlock(owner_.eventMutex);
      if (m1.isTrigger || m2.isTrigger) {
        if (m1.isTrigger) {
          owner_.queuedEvents.push_back(
              {QueuedContact::Kind::TriggerEnter, m1.entity, m2.entity, pt, n});
        }
        if (m2.isTrigger) {
          owner_.queuedEvents.push_back(
              {QueuedContact::Kind::TriggerEnter, m2.entity, m1.entity, pt, n});
        }
      } else {
        owner_.queuedEvents.push_back(
            {QueuedContact::Kind::CollisionEnter, m1.entity, m2.entity, pt, n});
      }
    }

    void OnContactRemoved(const JPH::SubShapeIDPair &inSubShapePair) override {
      BodyMeta m1{}, m2{};
      {
        std::lock_guard<std::mutex> lock(owner_.metaMutex);
        auto it1 = owner_.bodyIdToMeta.find(
            inSubShapePair.GetBody1ID().GetIndexAndSequenceNumber());
        auto it2 = owner_.bodyIdToMeta.find(
            inSubShapePair.GetBody2ID().GetIndexAndSequenceNumber());
        if (it1 == owner_.bodyIdToMeta.end() || it2 == owner_.bodyIdToMeta.end())
          return;
        m1 = it1->second;
        m2 = it2->second;
      }

      std::lock_guard<std::mutex> qlock(owner_.eventMutex);
      if (m1.isTrigger || m2.isTrigger) {
        if (m1.isTrigger) {
          owner_.queuedEvents.push_back(
              {QueuedContact::Kind::TriggerExit, m1.entity, m2.entity, {}, {}});
        }
        if (m2.isTrigger) {
          owner_.queuedEvents.push_back(
              {QueuedContact::Kind::TriggerExit, m2.entity, m1.entity, {}, {}});
        }
      } else {
        owner_.queuedEvents.push_back(
            {QueuedContact::Kind::CollisionExit, m1.entity, m2.entity, {}, {}});
      }
    }

  private:
    Impl &owner_;
  };

  bool initialized = false;
  std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
  std::unique_ptr<JPH::JobSystemThreadPool> jobSystem;
  ArcaneBPLayerInterface bpLayerInterface;
  ArcaneObjectVsBroadPhaseFilter objVsBpFilter;
  ArcaneObjectLayerPairFilter objPairFilter;
  std::unique_ptr<ArcaneContactListener> contactListener;
  std::unique_ptr<JPH::PhysicsSystem> physicsSystem;

  std::mutex metaMutex;
  std::unordered_map<uint64_t, BodyMeta> entityToBody;
  std::unordered_map<uint32_t, BodyMeta> bodyIdToMeta;

  std::unordered_map<uint64_t, CharacterEntry> entityToChar;
  std::unordered_map<uint64_t, VehicleRuntime> entityToVehicle;

  std::mutex eventMutex;
  std::vector<QueuedContact> queuedEvents;

  struct ChildMeshEntry {
    const Model *model = nullptr;
    Matrix localToRoot = MatrixIdentity();
    uint64_t guid = 0;
  };

  static void CollectMeshEntries(const Scene &scene, Entity root, Entity cur,
                                 const Matrix &localToRoot,
                                 const MeshModelResolver &meshResolver,
                                 std::vector<ChildMeshEntry> &out) {
    if (!meshResolver || !scene.IsAlive(cur))
      return;
    // Filhos que já possuem seu próprio Collider não são fundidos no pai.
    if (cur != root && scene.Get<Collider>(cur) != nullptr)
      return;

    AssetGuid modelGuid{};
    bool visible = true;
    if (const MeshRenderer *mr = scene.Get<MeshRenderer>(cur);
        mr && mr->model.IsValid()) {
      modelGuid = mr->model;
      visible = mr->visible;
    } else if (const SkinnedMeshRenderer *smr =
                   scene.Get<SkinnedMeshRenderer>(cur);
               smr && smr->model.IsValid()) {
      modelGuid = smr->model;
      visible = smr->visible;
    }

    if (visible && modelGuid.IsValid()) {
      if (const Model *m = meshResolver(modelGuid)) {
        out.push_back(ChildMeshEntry{m, localToRoot, modelGuid.value});
      }
    }

    scene.ForEachChild(cur, [&](Entity child) {
      const Transform3D *ct = scene.Get<Transform3D>(child);
      const Matrix childLocal = ct ? LocalMatrix(*ct) : MatrixIdentity();
      const Matrix childToRoot = MatrixMultiply(childLocal, localToRoot);
      CollectMeshEntries(scene, root, child, childToRoot, meshResolver, out);
    });
  }

  static uint64_t HashColliderConfig(const Collider &col,
                                     const RigidBody *rb,
                                     Vector3 scale,
                                     bool hasBoneAttach,
                                     const std::vector<ChildMeshEntry> &meshes) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&h](uint64_t v) {
      h ^= v;
      h *= 1099511628211ull;
    };
    auto mixF = [&](float f) {
      uint32_t bits = 0;
      std::memcpy(&bits, &f, sizeof(bits));
      mix(bits);
    };
    mix(static_cast<uint64_t>(col.shape));
    mixF(col.size.x);
    mixF(col.size.y);
    mixF(col.size.z);
    mixF(col.radius);
    mixF(col.height);
    mixF(col.offset.x);
    mixF(col.offset.y);
    mixF(col.offset.z);
    mix(col.isTrigger ? 1u : 0u);
    mix(static_cast<uint64_t>(col.layer));
    mix(static_cast<uint64_t>(static_cast<uint32_t>(col.mask)));
    mixF(scale.x);
    mixF(scale.y);
    mixF(scale.z);
    mix(hasBoneAttach ? 1u : 0u);
    if (rb) {
      mix(1u);
      mix(static_cast<uint64_t>(rb->bodyType));
      mixF(rb->mass);
      mixF(rb->gravityScale);
      mixF(rb->linearDamping);
      mixF(rb->angularDamping);
      mix((rb->lockRotX ? 1u : 0u) | (rb->lockRotY ? 2u : 0u) |
          (rb->lockRotZ ? 4u : 0u));
    } else {
      mix(0u);
    }
    mix(static_cast<uint64_t>(meshes.size()));
    for (const auto &entry : meshes) {
      mix(entry.guid);
      const float *mf = &entry.localToRoot.m0;
      for (int i = 0; i < 16; ++i)
        mixF(mf[i]);
    }
    return h;
  }

  static uint64_t HashCharConfig(const CharacterController &cc) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&h](uint64_t v) {
      h ^= v;
      h *= 1099511628211ull;
    };
    auto mixF = [&](float f) {
      uint32_t bits = 0;
      std::memcpy(&bits, &f, sizeof(bits));
      mix(bits);
    };
    mixF(cc.radius);
    mixF(cc.height);
    mixF(cc.maxSlopeDeg);
    mix(static_cast<uint64_t>(cc.layer));
    mix(static_cast<uint64_t>(static_cast<uint32_t>(cc.mask)));
    return h;
  }

  JPH::ShapeRefC BuildColliderShape(
      const Collider &col, Vector3 scale, bool allowMeshShape,
      const std::vector<ChildMeshEntry> &meshEntries) const {
    const float sx = std::max(0.01f, std::fabs(scale.x));
    const float sy = std::max(0.01f, std::fabs(scale.y));
    const float sz = std::max(0.01f, std::fabs(scale.z));

    JPH::ShapeRefC baseShape;
    const auto shapeKind = static_cast<ColliderShape>(col.shape);

    if (shapeKind == ColliderShape::Sphere) {
      const float r = std::max(0.01f, col.radius * std::max({sx, sy, sz}));
      baseShape = new JPH::SphereShape(r);
    } else if (shapeKind == ColliderShape::Capsule) {
      const float r = std::max(0.01f, col.radius * std::max(sx, sz));
      const float totalH = std::max(2.0f * r + 0.02f, col.height * sy);
      const float halfCyl = std::max(0.01f, (totalH - 2.0f * r) * 0.5f);
      baseShape = new JPH::CapsuleShape(halfCyl, r);
    } else if (shapeKind == ColliderShape::Mesh && allowMeshShape &&
               !meshEntries.empty()) {
      JPH::TriangleList tris;
      const Matrix rootScaleMat = MatrixScale(sx, sy, sz);
      for (const auto &entry : meshEntries) {
        const Model *meshModel = entry.model;
        if (!meshModel || meshModel->meshCount <= 0 || !meshModel->meshes)
          continue;
        const Matrix xform = MatrixMultiply(entry.localToRoot, rootScaleMat);
        for (int m = 0; m < meshModel->meshCount; ++m) {
          const Mesh &mesh = meshModel->meshes[m];
          if (!mesh.vertices || mesh.triangleCount <= 0)
            continue;
          for (int t = 0; t < mesh.triangleCount; ++t) {
            const int i0 = mesh.indices ? mesh.indices[t * 3 + 0] : (t * 3 + 0);
            const int i1 = mesh.indices ? mesh.indices[t * 3 + 1] : (t * 3 + 1);
            const int i2 = mesh.indices ? mesh.indices[t * 3 + 2] : (t * 3 + 2);
            if (i0 >= mesh.vertexCount || i1 >= mesh.vertexCount ||
                i2 >= mesh.vertexCount)
              continue;
            const Vector3 p0 = Vector3Transform(
                {mesh.vertices[i0 * 3], mesh.vertices[i0 * 3 + 1],
                 mesh.vertices[i0 * 3 + 2]},
                xform);
            const Vector3 p1 = Vector3Transform(
                {mesh.vertices[i1 * 3], mesh.vertices[i1 * 3 + 1],
                 mesh.vertices[i1 * 3 + 2]},
                xform);
            const Vector3 p2 = Vector3Transform(
                {mesh.vertices[i2 * 3], mesh.vertices[i2 * 3 + 1],
                 mesh.vertices[i2 * 3 + 2]},
                xform);
            tris.push_back(JPH::Triangle(JPH::Float3(p0.x, p0.y, p0.z),
                                         JPH::Float3(p1.x, p1.y, p1.z),
                                         JPH::Float3(p2.x, p2.y, p2.z)));
          }
        }
      }
      if (!tris.empty()) {
        JPH::MeshShapeSettings mss(std::move(tris));
        auto res = mss.Create();
        if (res.IsValid())
          baseShape = res.Get();
      }
    }

    if (!baseShape) {
      const float hx = std::max(0.01f, col.size.x * 0.5f * sx);
      const float hy = std::max(0.01f, col.size.y * 0.5f * sy);
      const float hz = std::max(0.01f, col.size.z * 0.5f * sz);
      baseShape = new JPH::BoxShape(JPH::Vec3(hx, hy, hz));
    }

    if (std::fabs(col.offset.x) > 1e-5f || std::fabs(col.offset.y) > 1e-5f ||
        std::fabs(col.offset.z) > 1e-5f) {
      const JPH::Vec3 scaledOffset(col.offset.x * sx, col.offset.y * sy,
                                   col.offset.z * sz);
      return new JPH::RotatedTranslatedShape(scaledOffset,
                                             JPH::Quat::sIdentity(), baseShape);
    }
    return baseShape;
  }

  void DestroyBodyByKey(uint64_t key) {
    auto it = entityToBody.find(key);
    if (it == entityToBody.end())
      return;
    JPH::BodyInterface &bi = physicsSystem->GetBodyInterface();
    const JPH::BodyID bid = it->second.bodyId;
    {
      std::lock_guard<std::mutex> lock(metaMutex);
      bodyIdToMeta.erase(bid.GetIndexAndSequenceNumber());
      entityToBody.erase(it);
    }
    if (!bid.IsInvalid()) {
      bi.RemoveBody(bid);
      bi.DestroyBody(bid);
    }
  }
};

// ------------------------------------------------------------------
// PhysicsServer Lifecycle

PhysicsServer::PhysicsServer() : impl_(std::make_unique<Impl>()) {}

PhysicsServer::~PhysicsServer() { Shutdown(); }

void PhysicsServer::Init() {
  if (impl_->initialized)
    return;

  AcquireJoltGlobal();

  constexpr JPH::uint kMaxBodies = 4096;
  constexpr JPH::uint kNumBodyMutexes = 0; // auto
  constexpr JPH::uint kMaxBodyPairs = 8192;
  constexpr JPH::uint kMaxContactConstraints = 4096;

  impl_->tempAllocator =
      std::make_unique<JPH::TempAllocatorImpl>(10 * 1024 * 1024);
  const unsigned int hwThreads = std::max(1u, std::thread::hardware_concurrency());
  const int workerThreads =
      static_cast<int>(std::clamp(hwThreads > 1 ? hwThreads - 1 : 1u, 1u, 4u));
  impl_->jobSystem = std::make_unique<JPH::JobSystemThreadPool>(
      JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, workerThreads);

  impl_->physicsSystem = std::make_unique<JPH::PhysicsSystem>();
  impl_->physicsSystem->Init(kMaxBodies, kNumBodyMutexes, kMaxBodyPairs,
                             kMaxContactConstraints, impl_->bpLayerInterface,
                             impl_->objVsBpFilter, impl_->objPairFilter);
  impl_->physicsSystem->SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));

  impl_->contactListener =
      std::make_unique<Impl::ArcaneContactListener>(*impl_);
  impl_->physicsSystem->SetContactListener(impl_->contactListener.get());

  impl_->initialized = true;
}

void PhysicsServer::Shutdown() {
  if (!impl_ || !impl_->initialized)
    return;

  ClearWorld();
  impl_->physicsSystem->SetContactListener(nullptr);
  impl_->contactListener.reset();
  impl_->physicsSystem.reset();
  impl_->jobSystem.reset();
  impl_->tempAllocator.reset();
  impl_->initialized = false;

  ReleaseJoltGlobal();
}

bool PhysicsServer::IsInitialized() const {
  return impl_ && impl_->initialized;
}

void PhysicsServer::ClearWorld() {
  if (!impl_ || !impl_->initialized)
    return;

  impl_->entityToChar.clear();
  impl_->entityToVehicle.clear();

  JPH::BodyInterface &bi = impl_->physicsSystem->GetBodyInterface();
  std::vector<JPH::BodyID> toDestroy;
  {
    std::lock_guard<std::mutex> lock(impl_->metaMutex);
    toDestroy.reserve(impl_->entityToBody.size());
    for (const auto &[_, meta] : impl_->entityToBody) {
      if (!meta.bodyId.IsInvalid())
        toDestroy.push_back(meta.bodyId);
    }
    impl_->entityToBody.clear();
    impl_->bodyIdToMeta.clear();
  }
  for (JPH::BodyID bid : toDestroy) {
    bi.RemoveBody(bid);
    bi.DestroyBody(bid);
  }

  std::lock_guard<std::mutex> qlock(impl_->eventMutex);
  impl_->queuedEvents.clear();
}

void PhysicsServer::SetGravity(Vector3 gravity) {
  if (!impl_ || !impl_->initialized)
    return;
  impl_->physicsSystem->SetGravity(ToJolt(gravity));
}

Vector3 PhysicsServer::GetGravity() const {
  if (!impl_ || !impl_->initialized)
    return Vector3{0.0f, -9.81f, 0.0f};
  return FromJolt(impl_->physicsSystem->GetGravity());
}

size_t PhysicsServer::ActiveBodyCount() const {
  if (!impl_ || !impl_->initialized)
    return 0;
  return impl_->entityToBody.size();
}

size_t PhysicsServer::ActiveCharacterCount() const {
  if (!impl_ || !impl_->initialized)
    return 0;
  return impl_->entityToChar.size();
}

// ------------------------------------------------------------------
// Sync & Step

void PhysicsServer::SyncAndStep(Scene &scene, float fixedDt, EventBus &events,
                                const WorldMatrixResolver &worldResolver,
                                const MeshModelResolver &meshResolver) {
  if (!impl_ || !impl_->initialized || fixedDt <= 0.0f)
    return;

  JPH::BodyInterface &bi = impl_->physicsSystem->GetBodyInterface();
  std::unordered_set<uint64_t> seenBodies;
  std::unordered_set<uint64_t> seenChars;

  // 1) Sincroniza entidades com Collider (+ opcional RigidBody / BoneAttachment)
  scene.ForEach<Collider>([&](Entity e, const Collider &col) {
    const uint64_t key = EntityKey(e);
    seenBodies.insert(key);

    const RigidBody *rb = scene.Get<RigidBody>(e);
    const bool hasBoneAttach = (scene.Get<BoneAttachment>(e) != nullptr);

    const Matrix world =
        worldResolver ? worldResolver(e) : WorldMatrix(scene, e);
    Vector3 pos{}, scale{1.0f, 1.0f, 1.0f};
    Quaternion rot = QuaternionIdentity();
    DecomposeMatrixSimple(world, pos, rot, scale);

    std::vector<Impl::ChildMeshEntry> meshEntries;
    if (col.shape == static_cast<int>(ColliderShape::Mesh) && meshResolver) {
      Impl::CollectMeshEntries(scene, e, e, MatrixIdentity(), meshResolver,
                               meshEntries);
    }

    const uint64_t cfgHash =
        Impl::HashColliderConfig(col, rb, scale, hasBoneAttach, meshEntries);

    auto it = impl_->entityToBody.find(key);
    const bool needsRebuild =
        (it == impl_->entityToBody.end()) || (it->second.configHash != cfgHash);

    if (needsRebuild) {
      if (it != impl_->entityToBody.end())
        impl_->DestroyBodyByKey(key);

      // Determina MotionType:
      // - BoneAttachment sempre é Kinematic (dirigido pelo osso a cada passo).
      // - Sem RigidBody: Trigger -> Kinematic (para detectar outros triggers/
      //   estáticos); Sólido -> Static.
      JPH::EMotionType motion = JPH::EMotionType::Static;
      if (hasBoneAttach) {
        motion = JPH::EMotionType::Kinematic;
      } else if (rb) {
        const auto bt = static_cast<BodyType>(rb->bodyType);
        if (bt == BodyType::Dynamic)
          motion = JPH::EMotionType::Dynamic;
        else if (bt == BodyType::Kinematic)
          motion = JPH::EMotionType::Kinematic;
        else
          motion = JPH::EMotionType::Static;
      } else if (col.isTrigger) {
        motion = JPH::EMotionType::Kinematic;
      }

      const bool isMoving = (motion != JPH::EMotionType::Static);
      JPH::ShapeRefC shape =
          impl_->BuildColliderShape(col, scale, !isMoving, meshEntries);

      JPH::BodyCreationSettings bcs(
          shape, JPH::RVec3(pos.x, pos.y, pos.z), ToJolt(rot), motion,
          MakeJoltObjectLayer(col.layer, isMoving));
      bcs.mIsSensor = col.isTrigger;
      if (motion == JPH::EMotionType::Kinematic || col.isTrigger) {
        // Permite detecção Hitbox (Kinematic Trigger) vs Hurtbox (Kinematic/Static Trigger)!
        bcs.mCollideKinematicVsNonDynamic = true;
      }

      if (motion == JPH::EMotionType::Dynamic && rb) {
        bcs.mOverrideMassProperties =
            JPH::EOverrideMassProperties::CalculateInertia;
        bcs.mMassPropertiesOverride.mMass = std::max(0.01f, rb->mass);
        bcs.mGravityFactor = rb->gravityScale;
        bcs.mLinearDamping = std::max(0.0f, rb->linearDamping);
        bcs.mAngularDamping = std::max(0.0f, rb->angularDamping);

        JPH::EAllowedDOFs dofs = JPH::EAllowedDOFs::All;
        if (rb->lockRotX)
          dofs = dofs & ~JPH::EAllowedDOFs::RotationX;
        if (rb->lockRotY)
          dofs = dofs & ~JPH::EAllowedDOFs::RotationY;
        if (rb->lockRotZ)
          dofs = dofs & ~JPH::EAllowedDOFs::RotationZ;
        bcs.mAllowedDOFs = dofs;
      }

      const JPH::BodyID bid = bi.CreateAndAddBody(
          bcs, isMoving ? JPH::EActivation::Activate
                        : JPH::EActivation::DontActivate);
      if (!bid.IsInvalid()) {
        Impl::BodyMeta meta;
        meta.entity = e;
        meta.layer = std::clamp(col.layer, 0, kMaxCollisionLayers - 1);
        meta.mask = static_cast<uint32_t>(col.mask);
        meta.isTrigger = col.isTrigger;
        meta.isDynamic = (motion == JPH::EMotionType::Dynamic);
        meta.configHash = cfgHash;
        meta.bodyId = bid;

        std::lock_guard<std::mutex> lock(impl_->metaMutex);
        impl_->entityToBody[key] = meta;
        impl_->bodyIdToMeta[bid.GetIndexAndSequenceNumber()] = meta;
      }
    } else if (!it->second.isDynamic) {
      // Atualiza corpos Kinematic / BoneAttachment / Static reposicionados
      bi.SetPositionAndRotationWhenChanged(
          it->second.bodyId, JPH::RVec3(pos.x, pos.y, pos.z), ToJolt(rot),
          JPH::EActivation::Activate);
    }
  });

  // Remove corpos cujas entidades morreram ou perderam Collider
  std::vector<uint64_t> staleBodies;
  for (const auto &[k, _] : impl_->entityToBody) {
    if (seenBodies.count(k) == 0)
      staleBodies.push_back(k);
  }
  for (uint64_t k : staleBodies)
    impl_->DestroyBodyByKey(k);

  // 2) Sincroniza entidades com CharacterController
  scene.ForEach<CharacterController>([&](Entity e, CharacterController &cc) {
    const uint64_t key = EntityKey(e);
    seenChars.insert(key);

    const Matrix world =
        worldResolver ? worldResolver(e) : WorldMatrix(scene, e);
    Vector3 pos{}, scale{1.0f, 1.0f, 1.0f};
    Quaternion rot = QuaternionIdentity();
    DecomposeMatrixSimple(world, pos, rot, scale);

    const uint64_t cfgHash = Impl::HashCharConfig(cc);
    auto it = impl_->entityToChar.find(key);
    if (it == impl_->entityToChar.end() || it->second.configHash != cfgHash) {
      const float r = std::max(0.05f, cc.radius);
      const float totalH = std::max(2.0f * r + 0.04f, cc.height);
      const float halfCyl = std::max(0.01f, (totalH - 2.0f * r) * 0.5f);

      JPH::Ref<JPH::Shape> capsule = new JPH::CapsuleShape(halfCyl, r);
      JPH::Ref<JPH::Shape> shifted = new JPH::RotatedTranslatedShape(
          JPH::Vec3(0.0f, totalH * 0.5f, 0.0f), JPH::Quat::sIdentity(),
          capsule);

      JPH::CharacterVirtualSettings settings;
      settings.mShape = shifted;
      settings.mMaxSlopeAngle = std::clamp(cc.maxSlopeDeg, 0.0f, 89.0f) * DEG2RAD;
      settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -r);
      settings.mUp = JPH::Vec3::sAxisY();

      Impl::CharacterEntry entry;
      entry.entity = e;
      entry.configHash = cfgHash;
      entry.character = new JPH::CharacterVirtual(
          &settings, JPH::RVec3(pos.x, pos.y, pos.z), ToJolt(rot), 0,
          impl_->physicsSystem.get());
      impl_->entityToChar[key] = std::move(entry);
    }
  });

  for (auto it = impl_->entityToChar.begin();
       it != impl_->entityToChar.end();) {
    it = (seenChars.count(it->first) == 0) ? impl_->entityToChar.erase(it)
                                           : std::next(it);
  }

  // 3) Avança simulação de corpos rígidos / triggers
  impl_->physicsSystem->Update(fixedDt, 1, impl_->tempAllocator.get(),
                               impl_->jobSystem.get());

  // 4) Avança CharacterControllers (gravidade, degraus, rampas, grounded)
  MaskBroadPhaseFilter bpFilter;
  JPH::BodyFilter defaultBodyFilter;
  JPH::ShapeFilter defaultShapeFilter;

  for (auto &[key, entry] : impl_->entityToChar) {
    if (!scene.IsAlive(entry.entity))
      continue;
    CharacterController *cc = scene.Get<CharacterController>(entry.entity);
    if (!cc || !entry.character)
      continue;

    entry.character->UpdateGroundVelocity();
    const bool wasGrounded =
        entry.character->GetGroundState() ==
        JPH::CharacterBase::EGroundState::OnGround;

    float vy = entry.verticalVel.y;
    if (wasGrounded && cc->desiredVelocity.y <= 0.0f) {
      vy = 0.0f;
    } else if (wasGrounded && cc->desiredVelocity.y > 0.0f) {
      vy = cc->desiredVelocity.y;
    } else {
      vy += cc->gravity * fixedDt;
    }
    entry.verticalVel.y = vy;

    entry.character->SetLinearVelocity(
        JPH::Vec3(cc->desiredVelocity.x, vy, cc->desiredVelocity.z));

    JPH::CharacterVirtual::ExtendedUpdateSettings extSettings;
    extSettings.mStickToFloorStepDown = JPH::Vec3(0.0f, -cc->stepHeight, 0.0f);
    extSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, cc->stepHeight, 0.0f);

    MaskObjectLayerFilter objFilter(static_cast<uint32_t>(cc->mask));
    entry.character->ExtendedUpdate(fixedDt, JPH::Vec3(0.0f, cc->gravity, 0.0f),
                                    extSettings, bpFilter, objFilter,
                                    defaultBodyFilter, defaultShapeFilter,
                                    *impl_->tempAllocator);

    cc->grounded = (entry.character->GetGroundState() ==
                    JPH::CharacterBase::EGroundState::OnGround);
    if (cc->grounded && entry.verticalVel.y < 0.0f)
      entry.verticalVel.y = 0.0f;

    if (Transform3D *t = scene.Get<Transform3D>(entry.entity)) {
      const JPH::RVec3 p = entry.character->GetPosition();
      t->position = Vector3{static_cast<float>(p.GetX()),
                            static_cast<float>(p.GetY()),
                            static_cast<float>(p.GetZ())};
    }
  }

  // 4b) Simula VehicleComponent (suspensão por raycast + direção arcade-tática
  // responsiva, compatível com rampas e modificadores de gravidade).
  scene.ForEach<VehicleComponent>([&](Entity e, VehicleComponent &vc) {
    Transform3D *t = scene.Get<Transform3D>(e);
    if (!t)
      return;
    const uint64_t key = EntityKey(e);
    auto &vr = impl_->entityToVehicle[key];

    // Direção frontal (+Z local rotacionado pelo yaw)
    const float yawRad = t->rotationDeg.y * DEG2RAD;
    const Vector3 fwd{std::sin(yawRad), 0.0f, std::cos(yawRad)};

    // Aceleração / frenagem / arrasto
    const float throttle = std::clamp(vc.throttleInput, -1.0f, 1.0f);
    if (vc.handbrake) {
      const float drag = std::min(std::fabs(vc.currentSpeed), vc.brakeForce * 1.35f * fixedDt);
      vc.currentSpeed -= (vc.currentSpeed >= 0.0f ? drag : -drag);
    } else if (std::fabs(throttle) > 0.01f) {
      const bool braking =
          (throttle > 0.0f && vc.currentSpeed < -0.5f) ||
          (throttle < 0.0f && vc.currentSpeed > 0.5f);
      const float accel = braking ? vc.brakeForce : vc.acceleration;
      vc.currentSpeed += throttle * accel * fixedDt;
    } else {
      const float drag = std::min(std::fabs(vc.currentSpeed), 6.5f * fixedDt);
      vc.currentSpeed -= (vc.currentSpeed >= 0.0f ? drag : -drag);
    }
    const float effMax =
        vc.maxSpeed / std::max(0.5f, std::sqrt(std::max(0.25f, vc.gravityScale)));
    vc.currentSpeed = std::clamp(vc.currentSpeed, -effMax * 0.45f, effMax);

    // Esterçamento proporcional à velocidade
    if (std::fabs(vc.currentSpeed) > 0.35f) {
      const float speedFactor =
          std::clamp(std::fabs(vc.currentSpeed) / 6.0f, 0.25f, 1.0f);
      const float dirSign = (vc.currentSpeed >= 0.0f) ? 1.0f : -1.0f;
      t->rotationDeg.y += std::clamp(vc.steerInput, -1.0f, 1.0f) *
                          vc.turnSpeedDeg * speedFactor * dirSign * fixedDt;
    }

    // Raycast de chão / rampa (ignora camada do próprio veículo usando World=1|Default=0)
    const float rayStartY = t->position.y + vc.suspensionHeight + 0.45f;
    const float rayLen = vc.suspensionHeight + 1.05f;
    RaycastHit gHit{};
    const bool hitGround =
        Raycast({t->position.x, rayStartY, t->position.z}, {0.0f, -1.0f, 0.0f},
                rayLen, gHit, CollisionLayerBit(1) | CollisionLayerBit(0));

    if (hitGround && gHit.entity != e &&
        (rayStartY - gHit.distance) >= t->position.y - 0.35f) {
      vc.grounded = true;
      vr.verticalVel = 0.0f;
      t->position.y = gHit.point.y;
    } else {
      vc.grounded = false;
      vr.verticalVel += (-19.62f * std::max(0.0f, vc.gravityScale)) * fixedDt;
      t->position.y += vr.verticalVel * fixedDt;
    }

    // Movimento horizontal com checagem frontal contra paredes
    const Vector3 stepMove = Vector3Scale(fwd, vc.currentSpeed * fixedDt);
    const float stepLen = Vector3Length(stepMove);
    if (stepLen > 1e-4f) {
      RaycastHit wallHit{};
      const Vector3 probeOrigin{t->position.x, t->position.y + 0.75f,
                                t->position.z};
      const Vector3 probeDir = Vector3Scale(stepMove, 1.0f / stepLen);
      if (Raycast(probeOrigin, probeDir, stepLen + 1.9f, wallHit,
                  CollisionLayerBit(1)) &&
          wallHit.entity != e && std::fabs(wallHit.normal.y) < 0.5f) {
        vc.currentSpeed *= -0.25f;
      } else {
        t->position.x += stepMove.x;
        t->position.z += stepMove.z;
      }
    }
  });

  // 5) Sincroniza de volta os RigidBodies dinâmicos para Transform3D
  for (const auto &[_, meta] : impl_->entityToBody) {
    if (!meta.isDynamic || !scene.IsAlive(meta.entity))
      continue;
    Transform3D *t = scene.Get<Transform3D>(meta.entity);
    if (!t)
      continue;

    JPH::RVec3 p{};
    JPH::Quat q{};
    bi.GetPositionAndRotation(meta.bodyId, p, q);
    const Vector3 worldPos{static_cast<float>(p.GetX()),
                           static_cast<float>(p.GetY()),
                           static_cast<float>(p.GetZ())};
    const Quaternion worldRot = FromJolt(q);

    const Entity parent = scene.Parent(meta.entity);
    if (!parent.IsValid()) {
      t->position = worldPos;
      t->rotationDeg = QuatToEulerDeg(worldRot);
    } else {
      const Matrix parentW =
          worldResolver ? worldResolver(parent) : WorldMatrix(scene, parent);
      const Matrix invParent = MatrixInvert(parentW);
      t->position = Vector3Transform(worldPos, invParent);
      Vector3 dummyP{}, dummyS{};
      Quaternion parentRot = QuaternionIdentity();
      DecomposeMatrixSimple(parentW, dummyP, parentRot, dummyS);
      t->rotationDeg = QuatToEulerDeg(
          QuaternionMultiply(QuaternionInvert(parentRot), worldRot));
    }
  }

  // 6) Publica eventos de colisão e trigger no EventBus (thread principal)
  std::vector<Impl::QueuedContact> localEvents;
  {
    std::lock_guard<std::mutex> qlock(impl_->eventMutex);
    localEvents.swap(impl_->queuedEvents);
  }
  for (const auto &ev : localEvents) {
    switch (ev.kind) {
    case Impl::QueuedContact::Kind::CollisionEnter:
      events.Publish(CollisionEnterEvent{ev.a, ev.b, ev.point, ev.normal});
      break;
    case Impl::QueuedContact::Kind::CollisionExit:
      events.Publish(CollisionExitEvent{ev.a, ev.b});
      break;
    case Impl::QueuedContact::Kind::TriggerEnter:
      events.Publish(TriggerEnterEvent{ev.a, ev.b});
      break;
    case Impl::QueuedContact::Kind::TriggerExit:
      events.Publish(TriggerExitEvent{ev.a, ev.b});
      break;
    }
  }
}

bool PhysicsServer::Raycast(Vector3 origin, Vector3 direction,
                            float maxDistance, RaycastHit &outHit,
                            uint32_t layerMask) const {
  if (!impl_ || !impl_->initialized || maxDistance <= 0.0f)
    return false;
  const float len = Vector3Length(direction);
  if (len < 1e-6f)
    return false;

  const Vector3 dir = Vector3Scale(direction, maxDistance / len);
  const JPH::RRayCast ray(JPH::RVec3(origin.x, origin.y, origin.z),
                          ToJolt(dir));
  JPH::RayCastResult hit;

  MaskBroadPhaseFilter bpFilter;
  MaskObjectLayerFilter objFilter(layerMask);
  if (!impl_->physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit, bpFilter,
                                                           objFilter)) {
    return false;
  }

  const JPH::RVec3 hitPos = ray.GetPointOnRay(hit.mFraction);
  outHit.point = Vector3{static_cast<float>(hitPos.GetX()),
                         static_cast<float>(hitPos.GetY()),
                         static_cast<float>(hitPos.GetZ())};
  outHit.distance = maxDistance * hit.mFraction;
  outHit.normal = Vector3{0.0f, 1.0f, 0.0f};
  outHit.entity = Entity{};

  {
    std::lock_guard<std::mutex> lock(impl_->metaMutex);
    auto it = impl_->bodyIdToMeta.find(hit.mBodyID.GetIndexAndSequenceNumber());
    if (it != impl_->bodyIdToMeta.end())
      outHit.entity = it->second.entity;
  }

  JPH::BodyLockRead bodyLock(impl_->physicsSystem->GetBodyLockInterface(),
                             hit.mBodyID);
  if (bodyLock.Succeeded()) {
    outHit.normal = FromJolt(
        bodyLock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, hitPos));
  }
  return true;
}

size_t PhysicsServer::OverlapSphere(Vector3 center, float radius,
                                    Entity *outEntities, size_t maxResults,
                                    uint32_t layerMask) const {
  if (!impl_ || !impl_->initialized || !outEntities || maxResults == 0 ||
      radius <= 0.0f) {
    return 0;
  }

  JPH::SphereShape shape(radius);
  JPH::CollideShapeSettings settings;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
  MaskBroadPhaseFilter bpFilter;
  MaskObjectLayerFilter objFilter(layerMask);

  const JPH::RMat44 xform =
      JPH::RMat44::sTranslation(JPH::RVec3(center.x, center.y, center.z));
  impl_->physicsSystem->GetNarrowPhaseQuery().CollideShape(
      &shape, JPH::Vec3::sReplicate(1.0f), xform, settings, JPH::RVec3::sZero(),
      collector, bpFilter, objFilter);

  size_t written = 0;
  std::lock_guard<std::mutex> lock(impl_->metaMutex);
  for (const auto &hit : collector.mHits) {
    if (written >= maxResults)
      break;
    auto it = impl_->bodyIdToMeta.find(hit.mBodyID2.GetIndexAndSequenceNumber());
    if (it == impl_->bodyIdToMeta.end())
      continue;
    const Entity ent = it->second.entity;
    bool dup = false;
    for (size_t i = 0; i < written; ++i) {
      if (outEntities[i] == ent) {
        dup = true;
        break;
      }
    }
    if (!dup)
      outEntities[written++] = ent;
  }
  return written;
}

size_t PhysicsServer::OverlapBox(Vector3 center, Vector3 halfExtents,
                                 Quaternion rotation, Entity *outEntities,
                                 size_t maxResults, uint32_t layerMask) const {
  if (!impl_ || !impl_->initialized || !outEntities || maxResults == 0)
    return 0;

  JPH::BoxShape shape(JPH::Vec3(std::max(0.01f, halfExtents.x),
                                std::max(0.01f, halfExtents.y),
                                std::max(0.01f, halfExtents.z)));
  JPH::CollideShapeSettings settings;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
  MaskBroadPhaseFilter bpFilter;
  MaskObjectLayerFilter objFilter(layerMask);

  const JPH::RMat44 xform = JPH::RMat44::sRotationTranslation(
      ToJolt(rotation), JPH::RVec3(center.x, center.y, center.z));
  impl_->physicsSystem->GetNarrowPhaseQuery().CollideShape(
      &shape, JPH::Vec3::sReplicate(1.0f), xform, settings, JPH::RVec3::sZero(),
      collector, bpFilter, objFilter);

  size_t written = 0;
  std::lock_guard<std::mutex> lock(impl_->metaMutex);
  for (const auto &hit : collector.mHits) {
    if (written >= maxResults)
      break;
    auto it = impl_->bodyIdToMeta.find(hit.mBodyID2.GetIndexAndSequenceNumber());
    if (it == impl_->bodyIdToMeta.end())
      continue;
    const Entity ent = it->second.entity;
    bool dup = false;
    for (size_t i = 0; i < written; ++i) {
      if (outEntities[i] == ent) {
        dup = true;
        break;
      }
    }
    if (!dup)
      outEntities[written++] = ent;
  }
  return written;
}

void PhysicsServer::AddImpulse(Entity e, Vector3 impulse) {
  if (!impl_ || !impl_->initialized)
    return;
  JPH::BodyID bid{};
  {
    std::lock_guard<std::mutex> lock(impl_->metaMutex);
    auto it = impl_->entityToBody.find(EntityKey(e));
    if (it == impl_->entityToBody.end())
      return;
    bid = it->second.bodyId;
  }
  impl_->physicsSystem->GetBodyInterface().AddImpulse(bid, ToJolt(impulse));
}

void PhysicsServer::SetLinearVelocity(Entity e, Vector3 velocity) {
  if (!impl_ || !impl_->initialized)
    return;
  JPH::BodyID bid{};
  {
    std::lock_guard<std::mutex> lock(impl_->metaMutex);
    auto it = impl_->entityToBody.find(EntityKey(e));
    if (it == impl_->entityToBody.end())
      return;
    bid = it->second.bodyId;
  }
  impl_->physicsSystem->GetBodyInterface().SetLinearVelocity(bid,
                                                             ToJolt(velocity));
}

Vector3 PhysicsServer::GetLinearVelocity(Entity e) const {
  if (!impl_ || !impl_->initialized)
    return Vector3{0.0f, 0.0f, 0.0f};
  JPH::BodyID bid{};
  {
    std::lock_guard<std::mutex> lock(impl_->metaMutex);
    auto it = impl_->entityToBody.find(EntityKey(e));
    if (it == impl_->entityToBody.end())
      return Vector3{0.0f, 0.0f, 0.0f};
    bid = it->second.bodyId;
  }
  return FromJolt(
      impl_->physicsSystem->GetBodyInterface().GetLinearVelocity(bid));
}

void PhysicsServer::SetGravityFactor(Entity e, float factor) {
  if (!impl_ || !impl_->initialized)
    return;
  JPH::BodyID bid{};
  {
    std::lock_guard<std::mutex> lock(impl_->metaMutex);
    auto it = impl_->entityToBody.find(EntityKey(e));
    if (it == impl_->entityToBody.end())
      return;
    bid = it->second.bodyId;
  }
  impl_->physicsSystem->GetBodyInterface().SetGravityFactor(bid, factor);
}

} // namespace engine
