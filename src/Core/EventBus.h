#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <spdlog/spdlog.h>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace Core {

// Шина событий.
//   Emit<T>(event)      — из любого потока, кладёт в очередь.
//   Subscribe<T>(fn)    — из главного потока (на этапе Init систем).
//   Dispatch()          — из главного потока, разгребает очередь и вызывает хендлеры.
//
// Такая модель гарантирует, что хендлеры всегда выполняются на главном потоке,
// а сетевые потоки только публикуют события.
class EventBus {
public:
    using Token = std::uint64_t;

    EventBus() = default;
    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;

    template<typename T>
    Token Subscribe(std::function<void(const T&)> handler)
    {
        const Token tok = m_nextToken.fetch_add(1, std::memory_order_relaxed);

        auto wrapper = [h = std::move(handler)](const void* e) {
            h(*static_cast<const T*>(e));
        };

        std::lock_guard lock(m_subMutex);
        m_subs[std::type_index(typeid(T))].push_back({tok, std::move(wrapper)});
        return tok;
    }

    void Unsubscribe(Token token)
    {
        std::lock_guard lock(m_subMutex);
        for (auto& [_, vec] : m_subs) {
            std::erase_if(vec, [token](const Subscription& s) {
                return s.token == token;
            });
        }
    }

    template<typename T>
    void Emit(T event)
    {
        QueuedEvent qe{
            std::type_index(typeid(T)),
            std::make_shared<T>(std::move(event))
        };

        std::lock_guard lock(m_queueMutex);
        m_queue.push_back(std::move(qe));
    }

    void Dispatch()
    {
        // Забираем всё, что накопилось, под коротким локом.
        std::vector<QueuedEvent> local;
        {
            std::lock_guard lock(m_queueMutex);
            local.swap(m_queue);
        }

        for (auto& ev : local) {
            // Снимок подписчиков — чтобы хендлер мог отписаться/подписаться
            // в процессе обработки, не сломав итерацию.
            std::vector<Subscription> snapshot;
            {
                std::lock_guard lock(m_subMutex);
                auto it = m_subs.find(ev.type);
                if (it == m_subs.end()) continue;
                snapshot = it->second;
            }
            try {
                for (auto& sub : snapshot) {
                    sub.fn(ev.payload.get());
                }
            } catch (const std::exception& e) {
                spdlog::error("[EventBus] Handler threw for event {}: {}",
                              ev.type.name(), e.what());
            } catch (...) {
                spdlog::error("[EventBus] Handler threw (non-std::exception) for event {}",
                              ev.type.name());
            }
        }
    }

private:
    struct Subscription {
        Token                            token;
        std::function<void(const void*)> fn;
    };

    struct QueuedEvent {
        std::type_index       type;
        std::shared_ptr<void> payload;
    };

    std::mutex m_subMutex;
    std::unordered_map<std::type_index, std::vector<Subscription>> m_subs;

    std::mutex               m_queueMutex;
    std::vector<QueuedEvent> m_queue;

    std::atomic<Token> m_nextToken{1};
};

} // namespace Core