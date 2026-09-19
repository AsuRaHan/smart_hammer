#pragma once

#include "Core/System.h"
#include "Core/EventBus.h"
#include "Events/ChatEvents.h"
#include "Systems/ChatStore.h"
#include "Systems/McpClient.h"
#include "Systems/ToolRegistry.h"

#include <condition_variable>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace SHam::Systems {

class AgentSystem final : public Core::System {
public:
    AgentSystem() = default;
    ~AgentSystem() override;

    AgentSystem(const AgentSystem&) = delete;
    AgentSystem& operator=(const AgentSystem&) = delete;

    std::string_view Name() const override { return "AgentSystem"; }

    bool Init(Core::SystemContext& ctx) override;
    void Shutdown() override;

private:
    struct ThinkResult {
        std::string content;
        std::string reasoning;
        bool        isError = false;
    };

    void OnChatMessage(const Events::ChatMessage& ev);
    void WorkerLoop(std::stop_token st);
    void HandleTask(const Events::ChatMessage& ev);

    ThinkResult ThinkStreaming(const Events::ChatMessage& ev,
                               const std::vector<StoredMessage>& history);

    // Выполняет один вызов инструмента: эмитит UI-события (tool_call/tool_result),
    // выбирает реализацию — локальную (приоритет) или MCP — и возвращает результат.
    std::string RunToolCall(const Events::ChatMessage& ev,
                            const std::string&        callId,
                            const std::string&        name,
                            const std::string&        arguments);

    Core::EventBus*       m_events   = nullptr;
    Core::EventBus::Token m_subToken = 0;
    ChatStore*            m_store    = nullptr;

    std::jthread                    m_worker;
    std::mutex                      m_tasksMtx;
    std::condition_variable         m_tasksCv;
    std::queue<Events::ChatMessage> m_tasks;
    std::unique_ptr<McpClient>      m_mcpClient;
    ToolRegistry                    m_tools;
    bool        m_llmEnabled   = false;
    std::string m_baseUrl;
    std::string m_apiKey;
    std::string m_model;
    std::string m_systemPrompt;
    int         m_timeoutSec   = 120;
    int         m_maxTokens    = 2048;
    double      m_temperature  = 0.7;
};

} // namespace SHam::Systems