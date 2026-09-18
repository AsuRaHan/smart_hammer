#include "Systems/WebSocketServer.h"

#include "Core/Config.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Systems {

namespace {
std::atomic<std::uint64_t> g_nextClientId{1};
}

void WebSocketServerDeleter::operator()(httplib::Server* p) const noexcept
{
    delete p;
}

std::string WebSocketServer::MakeClientId()
{
    return "c" + std::to_string(g_nextClientId.fetch_add(1, std::memory_order_relaxed));
}

WebSocketServer::~WebSocketServer()
{
    Shutdown();
}

bool WebSocketServer::Init(Core::SystemContext& ctx)
{
    if (!ctx.config.Get<bool>("ws.enabled", true)) {
        spdlog::info("[WebSocketServer] Disabled in config");
        return true;
    }

    m_host = ctx.config.Get<std::string>("ws.host", "0.0.0.0");
    m_port = ctx.config.Get<int>("ws.port", 8081);
    if (m_port <= 0 || m_port > 65535) {
        spdlog::error("[WebSocketServer] Invalid ws.port: {}", m_port);
        return false;
    }

    m_path = ctx.config.Get<std::string>("ws.path", "/ws");
    if (m_path.empty() || m_path.front() != '/') {
        spdlog::error("[WebSocketServer] Invalid ws.path: '{}'", m_path);
        return false;
    }

    m_events = &ctx.events;

    // Подписка: ответы от AgentSystem → в очередь нужного клиента.
    m_subToken = m_events->Subscribe<Events::ChatResponse>(
        [this](const Events::ChatResponse& ev) { OnChatResponse(ev); });
    
    m_deltaToken = m_events->Subscribe<Events::ChatDelta>(
    [this](const Events::ChatDelta& ev) { OnChatDelta(ev); });

    m_server.reset(new httplib::Server());

    m_server->WebSocket(m_path,
        [this](const httplib::Request& req, httplib::ws::WebSocket& ws)
        {
            const std::string id = MakeClientId();
            RunClient(id, req.remote_addr, ws);
        });

    if (!m_server->bind_to_port(m_host, m_port)) {
        spdlog::error("[WebSocketServer] Failed to bind {}:{}", m_host, m_port);
        m_server.reset();
        return false;
    }

    m_thread = std::jthread([this](std::stop_token) {
        spdlog::info("[WebSocketServer] Listening on ws://{}:{}{}",
                     m_host, m_port, m_path);
        m_server->listen_after_bind();
        spdlog::info("[WebSocketServer] Listener stopped");
    });

    return true;
}

void WebSocketServer::Shutdown()
{
    if (m_events && m_subToken) {
        m_events->Unsubscribe(m_subToken);
        m_subToken = 0;
    }
    if (m_events && m_deltaToken) {
        m_events->Unsubscribe(m_deltaToken);
        m_deltaToken = 0;
    }
    if (m_server) m_server->stop();

    // Разбудить все sender-потоки.
    {
        std::lock_guard lk(m_clientsMtx);
        for (auto& [_, c] : m_clients) {
            c->alive.store(false, std::memory_order_relaxed);
            c->cv.notify_all();
        }
    }

    if (m_thread.joinable()) m_thread.join();
    m_server.reset();
    m_events = nullptr;
}

void WebSocketServer::RunClient(const std::string&  clientId,
                                const std::string&  remoteAddr,
                                httplib::ws::WebSocket& ws)
{
    auto client    = std::make_shared<Client>();
    client->ws     = &ws;

    {
        std::lock_guard lk(m_clientsMtx);
        m_clients[clientId] = client;
    }

    spdlog::info("[WebSocketServer] {} connected from {}", clientId, remoteAddr);

    // Приветственный status — попадёт в очередь и уйдёт, как только
    // sender-поток стартует.
    {
        nlohmann::json hello = {
            {"type", "status"},
            {"payload", {
                {"state",    "ready"},
                {"clientId", clientId}
            }}
        };
        std::lock_guard lk(client->mtx);
        client->outgoing.push(hello.dump());
    }

    // --- Sender thread ---
    std::thread sender([client]() {
        while (client->alive.load(std::memory_order_relaxed)) {
            std::unique_lock lk(client->mtx);
            client->cv.wait(lk, [&] {
                return !client->outgoing.empty()
                    || !client->alive.load(std::memory_order_relaxed);
            });

            while (!client->outgoing.empty()
                && client->alive.load(std::memory_order_relaxed))
            {
                std::string msg = std::move(client->outgoing.front());
                client->outgoing.pop();
                lk.unlock();
                try {
                    client->ws->send(msg);
                } catch (const std::exception& e) {
                    spdlog::warn("[WebSocketServer] send failed: {}", e.what());
                }
                lk.lock();
            }
        }
    });

    // --- Read loop (в этом же потоке) ---
    std::string msg;
    while (client->alive.load(std::memory_order_relaxed)) {
        auto res = ws.read(msg);
        if (res == httplib::ws::ReadResult::Fail) break;

        if (res == httplib::ws::ReadResult::Text) {
            try {
                auto j    = nlohmann::json::parse(msg);
                auto type = j.value("type", std::string{});

                if (type == "chat") {
                    std::string text = j.value("payload", nlohmann::json::object())
                                         .value("text", std::string{});
                    if (!text.empty()) {
                        Events::ChatMessage ev;
                        ev.clientId = clientId;
                        ev.text     = std::move(text);
                        m_events->Emit(std::move(ev));
                    }
                } else if (type == "ping") {
                    // Мгновенный ответ pong из этого же потока — можно,
                    // sender не занят, а очередь под mutex.
                    nlohmann::json pong = {{"type", "pong"}, {"payload", {}}};
                    std::lock_guard lk(client->mtx);
                    client->outgoing.push(pong.dump());
                    client->cv.notify_one();
                } else {
                    spdlog::debug("[WebSocketServer] {} unknown type '{}'",
                                  clientId, type);
                }
            } catch (const std::exception& e) {
                spdlog::warn("[WebSocketServer] {} bad message: {}",
                             clientId, e.what());
            }
        }
        // Binary игнорируем.
    }

    spdlog::info("[WebSocketServer] {} disconnected", clientId);

    // --- Cleanup ---
    client->alive.store(false, std::memory_order_relaxed);
    client->cv.notify_all();
    if (sender.joinable()) sender.join();

    {
        std::lock_guard lk(m_clientsMtx);
        m_clients.erase(clientId);
    }
}

void WebSocketServer::SendTo(const std::string& clientId, const std::string& text)
{
    Enqueue(clientId, text);
}

void WebSocketServer::OnChatResponse(const Events::ChatResponse& ev)
{
    nlohmann::json j = {
        {"type", ev.isError ? "error" : "assistant"},
        {"payload", {{"text", ev.text}}}
    };
    Enqueue(ev.clientId, j.dump());
}

void WebSocketServer::OnChatDelta(const Events::ChatDelta& ev)
{
    nlohmann::json j = {
        {"type", "assistant_delta"},
        {"payload", {{"text", ev.text}}}
    };
    Enqueue(ev.clientId, j.dump());
}

void WebSocketServer::Enqueue(const std::string& clientId, const std::string& text)
{
    // Снимок целей под локом карты, пуш — вне его.
    std::vector<std::shared_ptr<Client>> targets;
    {
        std::lock_guard lk(m_clientsMtx);
        if (clientId.empty()) {
            targets.reserve(m_clients.size());
            for (auto& [_, c] : m_clients) targets.push_back(c);
        } else {
            auto it = m_clients.find(clientId);
            if (it != m_clients.end()) targets.push_back(it->second);
        }
    }

    for (auto& c : targets) {
        {
            std::lock_guard lk(c->mtx);
            if (!c->alive.load(std::memory_order_relaxed)) continue;
            c->outgoing.push(text);
        }
        c->cv.notify_one();
    }
}

} // namespace SHam::Systems