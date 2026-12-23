#pragma once

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace engine {

// Callable void() move-only com armazenamento inline (sem heap).
// Capturas maiores que kSize falham em tempo de compilação: capture ponteiros/handles/IDs, não cópias de dados.
class InplaceTask {
public:
    static constexpr size_t kSize = 64;

    InplaceTask() = default;

    template <typename F, typename D = std::decay_t<F>,
              typename = std::enable_if_t<!std::is_same_v<D, InplaceTask> && std::is_invocable_r_v<void, D&>>>
    InplaceTask(F&& f) {
        static_assert(sizeof(D) <= kSize, "Captura excede InplaceTask::kSize (64 bytes): capture ponteiros/handles.");
        static_assert(alignof(D) <= alignof(std::max_align_t), "Alinhamento excessivo para InplaceTask.");
        static_assert(std::is_nothrow_move_constructible_v<D>, "Callable precisa ser nothrow move constructible.");
        ::new (static_cast<void*>(buf_)) D(std::forward<F>(f));
        invoke_ = [](void* p) { (*static_cast<D*>(p))(); };
        relocate_ = [](void* dst, void* src) {
            ::new (dst) D(std::move(*static_cast<D*>(src)));
            static_cast<D*>(src)->~D();
        };
        destroy_ = [](void* p) { static_cast<D*>(p)->~D(); };
    }

    InplaceTask(InplaceTask&& o) noexcept { MoveFrom(o); }
    InplaceTask& operator=(InplaceTask&& o) noexcept {
        if (this != &o) {
            Reset();
            MoveFrom(o);
        }
        return *this;
    }
    InplaceTask(const InplaceTask&) = delete;
    InplaceTask& operator=(const InplaceTask&) = delete;
    ~InplaceTask() { Reset(); }

    explicit operator bool() const { return invoke_ != nullptr; }
    void operator()() { invoke_(buf_); }

private:
    void MoveFrom(InplaceTask& o) noexcept {
        if (!o.invoke_) return;
        o.relocate_(buf_, o.buf_);
        invoke_ = o.invoke_;
        relocate_ = o.relocate_;
        destroy_ = o.destroy_;
        o.invoke_ = nullptr;
        o.relocate_ = nullptr;
        o.destroy_ = nullptr;
    }
    void Reset() noexcept {
        if (destroy_) destroy_(buf_);
        invoke_ = nullptr;
        relocate_ = nullptr;
        destroy_ = nullptr;
    }

    alignas(std::max_align_t) unsigned char buf_[kSize];
    void (*invoke_)(void*) = nullptr;
    void (*relocate_)(void*, void*) = nullptr;
    void (*destroy_)(void*) = nullptr;
};

} // namespace engine
