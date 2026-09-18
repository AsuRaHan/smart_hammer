#pragma once

#include "Core/System.h"
#include "Core/EventBus.h"
#include "Events/ChatEvents.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include "Core/System.h"

namespace httplib {
    class Server;
    namespace ws { class WebSocket; }
}

namespace SHam::Systems {

struct WebSocketServerDeleter {
    void operator()(httplib::Server* p) const noexcept;
};

class WebSocketServer final : public Core::System {
public:
    WebSocketServer() = default;
    ~WebSocketServer() override;

    WebSocketServer(const WebSocketServer&) = delete;
    WebSocketServer& operator=(const WebSocketServer&) = delete;

    std::string_view Name() const override { return "WebSocketServer"; }

    bool Init(Core::SystemContext& ctx) override;
    void Shutdown() override;

    // Отправить сообщение клиенту. clientId == "" → broadcast.
    // Потокобезопасно — можно звать из любого потока.
    void SendTo(const std::string& clientId, const std::string& text);

    const std::string& Host() const { return m_host; }
    int                Port() const { return m_port; }
    const std::string& Path() const { return m_path; }

private:
    // Одно WS-подключение.
    struct Client {
        httplib::ws::WebSocket* ws = nullptr;

        std::mutex              mtx;
        std::condition_variable cv;
        std::queue<std::string> outgoing;
        std::atomic<bool>       alive{true};
    };

    void OnChatResponse(const Events::ChatResponse& ev);
    void OnChatDelta(const Events::ChatDelta& ev);
    void Enqueue(const std::string& clientId, const std::string& text);
    void RunClient(const std::string& clientId,
                   const std::string& remoteAddr,
                   httplib::ws::WebSocket& ws);

    static std::string MakeClientId();
    
    void OnChatListChanged(const Events::ChatListChanged& ev);
    void OnClientMessage(const std::string& clientId, const std::string& raw);
    void SendChatList(const std::string& clientId);
    void SendChatHistory(const std::string& clientId, const std::string& chatId);

private:
    Core::SystemManager*  m_systems     = nullptr;

    Core::EventBus::Token m_listToken   = 0;

    std::unique_ptr<httplib::Server, WebSocketServerDeleter> m_server;
    std::jthread                                             m_thread;

    std::mutex                                                m_clientsMtx;
    std::unordered_map<std::string, std::shared_ptr<Client>>  m_clients;

    Core::EventBus*       m_events   = nullptr;
    Core::EventBus::Token m_subToken = 0;
    Core::EventBus::Token m_deltaToken = 0;
    std::string m_host;
    std::string m_path;
    int         m_port = 0;
};

} // namespace SHam::Systems