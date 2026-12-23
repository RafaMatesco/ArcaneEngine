#pragma once

#include <cstddef>
#include <utility>
#include <vector>

namespace engine {

// Pool contíguo amigável ao cache L1/L2 com remoção O(1) via swap-and-pop.
// Elimina realocações no hot path (FixedUpdate/Update) e deslocamentos lineares O(N) de std::vector::erase.
template <typename T>
class FlatPool {
public:
    FlatPool() = default;
    explicit FlatPool(size_t initialCapacity) { items_.reserve(initialCapacity); }

    void Reserve(size_t capacity) { items_.reserve(capacity); }

    template <typename... Args>
    T& Emplace(Args&&... args) {
        items_.emplace_back(std::forward<Args>(args)...);
        return items_.back();
    }

    void Push(const T& item) { items_.push_back(item); }
    void Push(T&& item) { items_.push_back(std::move(item)); }

    // Remove o elemento no índice `idx` em O(1) trocando-o pelo último elemento ativo.
    void EraseSwap(size_t idx) {
        if (idx >= items_.size()) return;
        if (idx + 1 < items_.size()) {
            items_[idx] = std::move(items_.back());
        }
        items_.pop_back();
    }

    void Clear() { items_.clear(); }

    size_t Size() const { return items_.size(); }
    bool Empty() const { return items_.empty(); }

    T& operator[](size_t idx) { return items_[idx]; }
    const T& operator[](size_t idx) const { return items_[idx]; }

    auto begin() { return items_.begin(); }
    auto end() { return items_.end(); }
    auto begin() const { return items_.begin(); }
    auto end() const { return items_.end(); }

    const std::vector<T>& Data() const { return items_; }

private:
    std::vector<T> items_;
};

} // namespace engine
