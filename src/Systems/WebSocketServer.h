#pragma once

#include "Core/System.h"
#include "Core/EventBus.h"
#include "Events/ChatEvents.h"
#include "Llm/LlmEngine.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>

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

        std::string             chatId; // chatId из последнего пришедшего кадра "chat" (для точной отмены)
    };

    // Soft-cap на очередь исходящих. Если клиент не успевает читать —
    // не даём памяти улететь на длинном reasoning-стриме.
    static constexpr std::size_t kMaxOutgoing = 1000;

    void OnChatResponse(const Events::ChatResponse& ev);
    void OnChatDelta(const Events::ChatDelta& ev);
    void OnChatListChanged(const Events::ChatListChanged& ev);
    void OnToolApprovalRequest(const Events::ChatToolApprovalRequest& ev);

    void OnClientMessage(const std::string& clientId, const std::string& raw);
    void SendChatList(const std::string& clientId);
    void SendChatHistory(const std::string& clientId, const std::string& chatId);
    void SendToolsList(const std::string& clientId);
    void HandleToolToggle(const std::string& clientId,
                           const std::string& action,
                           const nlohmann::json& payload);

    void Enqueue(const std::string& clientId, const std::string& text);
    void RunClient(const std::string& clientId,
                   const std::string& remoteAddr,
                   httplib::ws::WebSocket& ws);

    static std::string MakeClientId();

private:
    Core::SystemManager*  m_systems = nullptr;
    Core::EventBus*       m_events  = nullptr;

    // Движок чат-модели (для локальной оценки контекста в SendChatHistory).
    SHam::Llm::LlmEngine* m_llmEngine = nullptr;

    Core::EventBus::Token m_subToken         = 0;  // ChatResponse
    Core::EventBus::Token m_deltaToken       = 0;  // ChatDelta
    Core::EventBus::Token m_listToken        = 0;  // ChatListChanged
    Core::EventBus::Token m_toolCallToken    = 0;  // ChatToolCall
    Core::EventBus::Token m_toolResultToken  = 0;  // ChatToolResult
    Core::EventBus::Token m_usageToken       = 0;  // ChatUsage
    Core::EventBus::Token m_approvalToken    = 0;  // ChatToolApprovalRequest

    std::unique_ptr<httplib::Server, WebSocketServerDeleter> m_server;
    std::jthread                                             m_thread;

    std::mutex                                                m_clientsMtx;
    std::unordered_map<std::string, std::shared_ptr<Client>>  m_clients;

    std::string m_host;
    std::string m_path;
    int         m_port = 0;
};

} // namespace SHam::Systems