#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine {

// Handle geracional: um Entity antigo nunca aponta para um slot reaproveitado.
struct Entity {
    static constexpr uint32_t kInvalid = 0xFFFFFFFFu;
    uint32_t index = kInvalid;
    uint32_t generation = 0;

    bool IsValid() const { return index != kInvalid; }
    friend bool operator==(Entity a, Entity b) { return a.index == b.index && a.generation == b.generation; }
    friend bool operator!=(Entity a, Entity b) { return !(a == b); }
};

namespace detail {
// IDs de tipo sem RTTI. O contador só é tocado na primeira instanciação de cada componente (init), nunca no hot path.
inline uint32_t NextComponentTypeId() {
    static uint32_t next = 0;
    return next++;
}
} // namespace detail

template <typename T>
uint32_t ComponentTypeId() {
    static const uint32_t id = detail::NextComponentTypeId();
    return id;
}

class IComponentStorage {
public:
    virtual ~IComponentStorage() = default;
    virtual void Remove(uint32_t entityIndex) = 0;
    virtual void Clear() = 0;
};

// Sparse set: componentes densos e contíguos (iteração cache-friendly), remoção O(1) por swap-and-pop.
template <typename T>
class ComponentStorage final : public IComponentStorage {
public:
    static constexpr uint32_t kNone = 0xFFFFFFFFu;

    T* Find(uint32_t ei) { return ei < sparse_.size() && sparse_[ei] != kNone ? &dense_[sparse_[ei]] : nullptr; }
    const T* Find(uint32_t ei) const {
        return ei < sparse_.size() && sparse_[ei] != kNone ? &dense_[sparse_[ei]] : nullptr;
    }

    T& Emplace(uint32_t ei, T value) {
        if (T* existing = Find(ei)) {
            *existing = std::move(value);
            return *existing;
        }
        if (ei >= sparse_.size()) sparse_.resize(static_cast<size_t>(ei) + 1, kNone);
        sparse_[ei] = static_cast<uint32_t>(dense_.size());
        dense_.push_back(std::move(value));
        owners_.push_back(ei);
        return dense_.back();
    }

    void Remove(uint32_t ei) override {
        if (ei >= sparse_.size() || sparse_[ei] == kNone) return;
        const uint32_t di = sparse_[ei];
        const uint32_t last = static_cast<uint32_t>(dense_.size()) - 1;
        if (di != last) {
            dense_[di] = std::move(dense_[last]);
            owners_[di] = owners_[last];
            sparse_[owners_[di]] = di;
        }
        dense_.pop_back();
        owners_.pop_back();
        sparse_[ei] = kNone;
    }

    void Clear() override {
        dense_.clear();
        owners_.clear();
        sparse_.clear();
    }

    size_t Size() const { return dense_.size(); }
    T& DenseAt(size_t i) { return dense_[i]; }
    uint32_t OwnerAt(size_t i) const { return owners_[i]; }
    const T& DenseAt(size_t i) const { return dense_[i]; }

private:
    std::vector<T> dense_;
    std::vector<uint32_t> owners_;
    std::vector<uint32_t> sparse_;
};

// Scene: mundo genérico de entidades + componentes + hierarquia pai/filho. Agnóstica a gameplay.
//
// Regras de segurança:
//  - Destroy() é SEMPRE adiado até FlushDestroyed() e remove a subárvore inteira (filhos recursivamente).
//  - Ponteiros de Get<T>() valem até o próximo Add/Remove do mesmo tipo T (o vetor denso pode realocar).
//  - Não chame Add<T>/Remove<T> dentro de ForEach<T>; enfileire no DeferredCommandQueue.
class Scene {
public:
    Entity Create(std::string name = {}) {
        uint32_t idx;
        if (!free_.empty()) {
            idx = free_.back();
            free_.pop_back();
        } else {
            idx = static_cast<uint32_t>(slots_.size());
            slots_.push_back({});
            names_.emplace_back();
        }
        Slot& s = slots_[idx];
        s.alive = true;
        s.parent = Entity::kInvalid;
        s.firstChild = Entity::kInvalid;
        s.prevSibling = Entity::kInvalid;
        s.nextSibling = Entity::kInvalid;
        names_[idx] = std::move(name);
        ++aliveCount_;
        return Entity{ idx, s.generation };
    }

    void Destroy(Entity e) {
        if (IsAlive(e)) pendingDestroy_.push_back(e);
    }

    void FlushDestroyed() {
        for (size_t i = 0; i < pendingDestroy_.size(); ++i) {
            const Entity e = pendingDestroy_[i];
            if (!IsAlive(e)) continue;
            // Enfileira filhos antes de desvincular e aposentar este nó (destruição em cascata sem recursão).
            uint32_t child = slots_[e.index].firstChild;
            while (child != Entity::kInvalid) {
                const uint32_t next = slots_[child].nextSibling;
                if (slots_[child].alive) {
                    pendingDestroy_.push_back(Entity{ child, slots_[child].generation });
                }
                slots_[child].parent = Entity::kInvalid;
                slots_[child].prevSibling = Entity::kInvalid;
                slots_[child].nextSibling = Entity::kInvalid;
                child = next;
            }
            slots_[e.index].firstChild = Entity::kInvalid;
            UnlinkFromParent(e.index);

            for (auto& s : storages_) {
                if (s) s->Remove(e.index);
            }
            Retire(e.index);
        }
        pendingDestroy_.clear();
    }

    bool IsAlive(Entity e) const {
        return e.index < slots_.size() && slots_[e.index].alive && slots_[e.index].generation == e.generation;
    }

    size_t Count() const { return aliveCount_; }

    const std::string& Name(Entity e) const { return IsAlive(e) ? names_[e.index] : kEmptyName(); }
    void SetName(Entity e, std::string name) {
        if (IsAlive(e)) names_[e.index] = std::move(name);
    }

    // --- Hierarquia Pai/Filho (O(1) para anexar/desanexar, sem alocações por nó) ---

    Entity Parent(Entity e) const {
        if (!IsAlive(e)) return Entity{};
        const uint32_t p = slots_[e.index].parent;
        if (p == Entity::kInvalid || !slots_[p].alive) return Entity{};
        return Entity{ p, slots_[p].generation };
    }

    bool HasChildren(Entity e) const {
        return IsAlive(e) && slots_[e.index].firstChild != Entity::kInvalid;
    }

    bool IsAncestorOf(Entity ancestor, Entity descendant) const {
        if (!IsAlive(ancestor) || !IsAlive(descendant)) return false;
        uint32_t cur = slots_[descendant.index].parent;
        while (cur != Entity::kInvalid) {
            if (cur == ancestor.index) return true;
            cur = slots_[cur].parent;
        }
        return false;
    }

    // Passar parent inválido desanexa 'child' para a raiz. Retorna false em caso de ciclo ou entidade morta.
    bool SetParent(Entity child, Entity parent) {
        if (!IsAlive(child)) return false;
        if (parent.IsValid()) {
            if (!IsAlive(parent)) return false;
            if (child == parent || IsAncestorOf(child, parent)) return false;
        }
        const uint32_t newParentIdx = parent.IsValid() ? parent.index : Entity::kInvalid;
        if (slots_[child.index].parent == newParentIdx) return true;

        UnlinkFromParent(child.index);
        if (newParentIdx != Entity::kInvalid) {
            Slot& cs = slots_[child.index];
            Slot& ps = slots_[newParentIdx];
            cs.parent = newParentIdx;
            cs.prevSibling = Entity::kInvalid;
            cs.nextSibling = ps.firstChild;
            if (ps.firstChild != Entity::kInvalid) {
                slots_[ps.firstChild].prevSibling = child.index;
            }
            ps.firstChild = child.index;
        }
        return true;
    }

    template <typename F>
    void ForEachRoot(F&& fn) const {
        for (uint32_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive && slots_[i].parent == Entity::kInvalid) {
                fn(Entity{ i, slots_[i].generation });
            }
        }
    }

    template <typename F>
    void ForEachChild(Entity parent, F&& fn) const {
        if (!IsAlive(parent)) return;
        uint32_t c = slots_[parent.index].firstChild;
        while (c != Entity::kInvalid) {
            const uint32_t next = slots_[c].nextSibling;
            if (slots_[c].alive) fn(Entity{ c, slots_[c].generation });
            c = next;
        }
    }

    // --- Componentes ---

    // Retorna nullptr se a entidade estiver morta.
    template <typename T>
    T* Add(Entity e, T value = {}) {
        if (!IsAlive(e)) return nullptr;
        return &StorageOf<T>(true)->Emplace(e.index, std::move(value));
    }

    template <typename T>
    T* Get(Entity e) {
        if (!IsAlive(e)) return nullptr;
        auto* s = StorageOf<T>(false);
        return s ? s->Find(e.index) : nullptr;
    }

    template <typename T>
    const T* Get(Entity e) const {
        if (!IsAlive(e)) return nullptr;
        const auto* s = StorageOf<T>(false);
        return s ? s->Find(e.index) : nullptr;
    }

    template <typename T>
    bool Has(Entity e) const { return Get<T>(e) != nullptr; }

    template <typename T>
    void Remove(Entity e) {
        if (!IsAlive(e)) return;
        if (auto* s = StorageOf<T>(false)) s->Remove(e.index);
    }

    // fn(Entity, T&). Itera apenas entidades que possuem T (denso, sem saltos).
    template <typename T, typename F>
    void ForEach(F&& fn) {
        auto* s = StorageOf<T>(false);
        if (!s) return;
        for (size_t i = 0; i < s->Size(); ++i) {
            const uint32_t idx = s->OwnerAt(i);
            fn(Entity{ idx, slots_[idx].generation }, s->DenseAt(i));
        }
    }

    template <typename T, typename F>
    void ForEach(F&& fn) const {
        const auto* s = StorageOf<T>(false);
        if (!s) return;
        for (size_t i = 0; i < s->Size(); ++i) {
            const uint32_t idx = s->OwnerAt(i);
            fn(Entity{ idx, slots_[idx].generation }, s->DenseAt(i));
        }
    }

    // fn(Entity) para toda entidade viva.
    template <typename F>
    void ForEachEntity(F&& fn) const {
        for (uint32_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive) fn(Entity{ i, slots_[i].generation });
        }
    }

    // Remove tudo. Handles antigos ficam inválidos (geração incrementada).
    void Clear() {
        for (auto& s : storages_) {
            if (s) s->Clear();
        }
        pendingDestroy_.clear();
        free_.clear();
        for (uint32_t i = static_cast<uint32_t>(slots_.size()); i-- > 0;) {
            if (slots_[i].alive) Retire(i);
            else free_.push_back(i);
        }
    }

private:
    struct Slot {
        uint32_t generation = 1;
        uint32_t parent = Entity::kInvalid;
        uint32_t firstChild = Entity::kInvalid;
        uint32_t prevSibling = Entity::kInvalid;
        uint32_t nextSibling = Entity::kInvalid;
        bool alive = false;
    };

    static const std::string& kEmptyName() {
        static const std::string empty;
        return empty;
    }

    void UnlinkFromParent(uint32_t idx) {
        Slot& s = slots_[idx];
        if (s.parent == Entity::kInvalid) return;
        Slot& ps = slots_[s.parent];
        if (s.prevSibling != Entity::kInvalid) {
            slots_[s.prevSibling].nextSibling = s.nextSibling;
        } else if (ps.firstChild == idx) {
            ps.firstChild = s.nextSibling;
        }
        if (s.nextSibling != Entity::kInvalid) {
            slots_[s.nextSibling].prevSibling = s.prevSibling;
        }
        s.parent = Entity::kInvalid;
        s.prevSibling = Entity::kInvalid;
        s.nextSibling = Entity::kInvalid;
    }

    void Retire(uint32_t idx) {
        Slot& s = slots_[idx];
        s.alive = false;
        s.parent = Entity::kInvalid;
        s.firstChild = Entity::kInvalid;
        s.prevSibling = Entity::kInvalid;
        s.nextSibling = Entity::kInvalid;
        if (++s.generation == 0) s.generation = 1;
        names_[idx].clear();
        free_.push_back(idx);
        --aliveCount_;
    }

    template <typename T>
    ComponentStorage<T>* StorageOf(bool create) {
        const uint32_t id = ComponentTypeId<T>();
        if (id >= storages_.size()) {
            if (!create) return nullptr;
            storages_.resize(static_cast<size_t>(id) + 1);
        }
        if (!storages_[id]) {
            if (!create) return nullptr;
            storages_[id] = std::make_unique<ComponentStorage<T>>();
        }
        return static_cast<ComponentStorage<T>*>(storages_[id].get());
    }

    template <typename T>
    const ComponentStorage<T>* StorageOf(bool) const {
        const uint32_t id = ComponentTypeId<T>();
        if (id >= storages_.size() || !storages_[id]) return nullptr;
        return static_cast<const ComponentStorage<T>*>(storages_[id].get());
    }

    std::vector<Slot> slots_;
    std::vector<std::string> names_;
    std::vector<uint32_t> free_;
    std::vector<Entity> pendingDestroy_;
    std::vector<std::unique_ptr<IComponentStorage>> storages_;
    size_t aliveCount_ = 0;
};

} // namespace engine
