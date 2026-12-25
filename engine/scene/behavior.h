#pragma once

#include "components.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine {

struct EngineContext;

// Contrato base para comportamentos de gameplay em C++ nativo (zero overhead,
// 100% desacoplado da engine). O jogo registra suas subclasses no
// BehaviorRegistry na inicialização.
class IBehavior {
public:
  virtual ~IBehavior() = default;
  virtual void OnStart(Scene &, Entity, EngineContext *) {}
  virtual void OnFixedUpdate(Scene &, Entity, EngineContext *,
                             float /*fixedDt*/) {}
  virtual void OnUpdate(Scene &, Entity, EngineContext *, float /*dt*/) {}
  virtual void OnDestroy(Scene &, Entity) {}
};

// Fábrica de Behaviors por nome (integra-se com BehaviorComponent serializado).
class BehaviorRegistry {
public:
  using FactoryFn = std::unique_ptr<IBehavior> (*)();

  template <typename T> void Register(std::string name) {
    static_assert(std::is_base_of_v<IBehavior, T>,
                  "T deve herdar de engine::IBehavior");
    if (factories_.find(name) == factories_.end()) {
      names_.push_back(name);
    }
    factories_[std::move(name)] = []() -> std::unique_ptr<IBehavior> {
      return std::make_unique<T>();
    };
  }

  std::unique_ptr<IBehavior> Create(const std::string &name) const {
    auto it = factories_.find(name);
    return (it != factories_.end()) ? it->second() : nullptr;
  }

  bool Has(const std::string &name) const {
    return factories_.find(name) != factories_.end();
  }

  const std::vector<std::string> &Names() const { return names_; }

private:
  std::unordered_map<std::string, FactoryFn> factories_;
  std::vector<std::string> names_;
};

// Executor de ciclo de vida de Behaviors ativos em uma Scene.
class BehaviorRunner {
public:
  void Clear(Scene &scene) {
    for (auto &[_, entry] : active_) {
      if (entry.instance)
        entry.instance->OnDestroy(scene, entry.entity);
    }
    active_.clear();
  }

  void Clear() { active_.clear(); }

  void Sync(Scene &scene, const BehaviorRegistry &registry,
            EngineContext *ctx = nullptr) {
    std::unordered_set<uint64_t> seen;
    scene.ForEach<BehaviorComponent>(
        [&](Entity e, const BehaviorComponent &bc) {
          if (!bc.enabled || bc.behaviorName.empty())
            return;
          const uint64_t key = Key(e);
          seen.insert(key);
          auto it = active_.find(key);
          if (it != active_.end() && it->second.name == bc.behaviorName)
            return;

          if (it != active_.end() && it->second.instance) {
            it->second.instance->OnDestroy(scene, it->second.entity);
          }
          if (auto inst = registry.Create(bc.behaviorName)) {
            IBehavior *raw = inst.get();
            active_[key] = Entry{e, bc.behaviorName, std::move(inst)};
            raw->OnStart(scene, e, ctx);
          } else {
            active_.erase(key);
          }
        });

    for (auto it = active_.begin(); it != active_.end();) {
      if (seen.count(it->first) == 0) {
        if (it->second.instance)
          it->second.instance->OnDestroy(scene, it->second.entity);
        it = active_.erase(it);
      } else {
        ++it;
      }
    }
  }

  void FixedUpdate(Scene &scene, EngineContext *ctx, float fixedDt) {
    for (auto &[_, entry] : active_) {
      if (entry.instance && scene.IsAlive(entry.entity)) {
        entry.instance->OnFixedUpdate(scene, entry.entity, ctx, fixedDt);
      }
    }
  }

  void Update(Scene &scene, EngineContext *ctx, float dt) {
    for (auto &[_, entry] : active_) {
      if (entry.instance && scene.IsAlive(entry.entity)) {
        entry.instance->OnUpdate(scene, entry.entity, ctx, dt);
      }
    }
  }

  size_t ActiveCount() const { return active_.size(); }

private:
  struct Entry {
    Entity entity{};
    std::string name;
    std::unique_ptr<IBehavior> instance;
  };

  static uint64_t Key(Entity e) {
    return (static_cast<uint64_t>(e.generation) << 32) |
           static_cast<uint64_t>(e.index);
  }

  std::unordered_map<uint64_t, Entry> active_;
};

} // namespace engine
