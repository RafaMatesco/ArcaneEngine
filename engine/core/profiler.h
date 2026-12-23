#pragma once

#include <array>
#include <chrono>
#include <cstddef>

namespace engine {

// Fases medidas pelo EngineLoop. Enum fixo (sem strings) para manter o custo por frame em 2 leituras de clock por fase.
enum class Phase : size_t { Input, FixedUpdate, Update, LateUpdate, Commands, Render, Present, Count };

inline constexpr const char* PhaseName(Phase p) {
    constexpr const char* kNames[] = { "Input", "FixedUpdate", "Update", "LateUpdate", "Commands", "Render", "Present" };
    return kNames[static_cast<size_t>(p)];
}

struct FrameSample {
    std::array<float, static_cast<size_t>(Phase::Count)> ms{};
    float totalMs = 0.0f;
    int fixedSteps = 0;
};

// Profiler de CPU por fase: ring buffer de tamanho fixo, zero alocação, sem locks (somente thread principal).
// "Present" inclui a espera de VSync/targetFps do EndDrawing: subtraia-a para obter o custo real de CPU.
class Profiler {
public:
    static constexpr size_t kHistory = 240;

    void BeginFrame() {
        current_ = FrameSample{};
        frameStart_ = Clock::now();
    }

    void EndFrame() {
        current_.totalMs = MsSince(frameStart_);
        head_ = (head_ + 1) % kHistory;
        history_[head_] = current_;
        if (count_ < kHistory) ++count_;
    }

    void Add(Phase p, float ms) { current_.ms[static_cast<size_t>(p)] += ms; }
    void AddFixedStep() { ++current_.fixedSteps; }

    // i = 0 é o frame mais recente; i = Count()-1 é o mais antigo.
    const FrameSample& Get(size_t i) const { return history_[(head_ + kHistory - i) % kHistory]; }
    size_t Count() const { return count_; }
    const FrameSample& Last() const { return history_[head_]; }

    using Clock = std::chrono::steady_clock;
    static float MsSince(Clock::time_point t) {
        return std::chrono::duration<float, std::milli>(Clock::now() - t).count();
    }

private:
    std::array<FrameSample, kHistory> history_{};
    FrameSample current_{};
    Clock::time_point frameStart_{};
    size_t head_ = 0;
    size_t count_ = 0;
};

class ScopedPhase {
public:
    ScopedPhase(Profiler& prof, Phase phase) : prof_(prof), phase_(phase), start_(Profiler::Clock::now()) {}
    ~ScopedPhase() { prof_.Add(phase_, Profiler::MsSince(start_)); }
    ScopedPhase(const ScopedPhase&) = delete;
    ScopedPhase& operator=(const ScopedPhase&) = delete;

private:
    Profiler& prof_;
    Phase phase_;
    Profiler::Clock::time_point start_;
};

} // namespace engine
