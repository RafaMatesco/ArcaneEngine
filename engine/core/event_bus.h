#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace engine {

// Barramento de Eventos Tipado (Observer / Event Bus) sem overhead de RTTI ou strings.
// Permite comunicação totalmente desacoplada entre sistemas de simulação, áudio e UI/HUD.
class EventBus {
public:
    template <typename EventT>
    using Handler = std::function<void(const EventT&)>;

    template <typename EventT>
    void Subscribe(Handler<EventT> handler) {
        if (!handler) return;
        Channel<EventT>& ch = GetOrCreateChannel<EventT>();
        ch.handlers.push_back(std::move(handler));
    }

    template <typename EventT>
    void Publish(const EventT& event) const {
        const size_t id = TypeId<EventT>();
        if (id >= channels_.size() || !channels_[id]) return;
        const auto* ch = static_cast<const Channel<EventT>*>(channels_[id].get());
        for (const auto& fn : ch->handlers) {
            fn(event);
        }
    }

    void Clear() {
        channels_.clear();
    }

private:
    struct IChannel {
        virtual ~IChannel() = default;
    };

    template <typename EventT>
    struct Channel final : IChannel {
        std::vector<Handler<EventT>> handlers;
    };

    static size_t NextTypeId() {
        static size_t counter = 0;
        return counter++;
    }

    template <typename EventT>
    static size_t TypeId() {
        static const size_t id = NextTypeId();
        return id;
    }

    template <typename EventT>
    Channel<EventT>& GetOrCreateChannel() {
        const size_t id = TypeId<EventT>();
        if (id >= channels_.size()) {
            channels_.resize(id + 1);
        }
        if (!channels_[id]) {
            channels_[id] = std::make_unique<Channel<EventT>>();
        }
        return *static_cast<Channel<EventT>*>(channels_[id].get());
    }

    std::vector<std::unique_ptr<IChannel>> channels_;
};

} // namespace engine
