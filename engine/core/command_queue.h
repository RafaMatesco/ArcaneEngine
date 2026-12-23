#pragma once

#include <functional>
#include <utility>
#include <vector>

namespace engine {

// Fila de Comandos Adiados (Deferred Command Queue):
// Garante que mutações estruturais (spawn/despawn, resets de cena, trocas de fase)
// ocorram somente após o término das iterações de FixedUpdate e Update.
class DeferredCommandQueue {
public:
    using Command = std::function<void()>;

    void Enqueue(Command cmd) {
        if (cmd) {
            pending_.push_back(std::move(cmd));
        }
    }

    void Flush() {
        if (pending_.empty()) return;
        // Move para buffer local permitindo que um comando enfileire novos comandos para o próximo flush com segurança
        executing_.clear();
        executing_.swap(pending_);
        for (auto& cmd : executing_) {
            cmd();
        }
        executing_.clear();
    }

    void Clear() {
        pending_.clear();
    }

    bool Empty() const { return pending_.empty(); }

private:
    std::vector<Command> pending_;
    std::vector<Command> executing_;
};

} // namespace engine
