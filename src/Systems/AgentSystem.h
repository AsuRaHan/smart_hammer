#pragma once

#include "Core/System.h"
#include "Core/EventBus.h"
#include "Events/ChatEvents.h"
#include "Systems/ChatStore.h"
#include "Llm/LlmEngine.h"
#include "Llm/LlmEngineFactory.h"
#include "Systems/McpClient.h"
#include "Tools/ITool.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace SHam::Systems {

using SHam::Llm::TokenCount;

// Координатор чата: подписка на сообщения, очередь задач, воркер, хранилище.
// Логика модели (стрим + tool calls) вынесена в LlmEngine, а сами тулы — в
// отдельные файлы по src/Tools/. AgentSystem теперь очень тонкий слой.
class AgentSystem final : public Core::System {
public:
    AgentSystem() = default;
    ~AgentSystem() override;

    AgentSystem(const AgentSystem&) = delete;
    AgentSystem& operator=(const AgentSystem&) = delete;

    std::string_view Name() const override { return "AgentSystem"; }

    // Публичный доступ к движку — WebSocketServer достаёт именно AgentSystem и
    // вызывает Engine(), а не Get<Llm::LlmEngine>() (того в системе нет).
    SHam::Llm::LlmEngine* Engine() { return m_llmClient.get(); }

    bool Init(Core::SystemContext& ctx) override;
    void Shutdown() override;

private:
    void OnChatMessage(const Events::ChatMessage& ev);
    void WorkerLoop(std::stop_token st);
    void HandleTask(const Events::ChatMessage& ev);
    void OnChatStop(const Events::ChatStop& ev);

    Core::EventBus*       m_events   = nullptr;
    Core::EventBus::Token m_subToken = 0;
    Core::EventBus::Token m_stopToken = 0;
    ChatStore*            m_store    = nullptr;

    // Настройки LLM (из конфига).
    SHam::Llm::EngineConfig m_llmConfig;

    // ID активного клиента и чата. Хранятся здесь, чтобы при делегировании
    // подзадачи в DelegateTaskTool субагент знал, в какой чат и какому клиенту
    // пробрасывать события UI (плашки subagent:*).
    std::string m_activeClientId;
    std::string m_activeChatId;
    // Локальные тулы — каждый в отдельном классе. Собраны здесь как член
    // класса (а не как локальная переменная): на MSVC 14.44 (VS Build Tools
    // 2022) локальное "std::vector<std::unique_ptr<ITool>>" в теле функции
    // ломает сборку через сломанный vector(initializer_list). Член движется в
    // LlmEngine (ownership transfer) — после него m_localTools пуст.
    std::vector<std::shared_ptr<ITool>> m_localTools;

    // Движок чат-модели + MCP (если включён). Создаётся через LlmEngineFactory::Create.
    // Несколько серверов — каждый в отдельном unique_ptr. Вектор ownership transfer'ится
    // в LlmEngine через move в Init().
    std::unique_ptr<SHam::Llm::LlmEngine> m_llmClient;
    std::vector<std::unique_ptr<McpClient>> m_mcpClients;

    std::stop_source m_stopSource;

    // Мьютекс для безопасного чтения/записи активного чата и клиента
    // (воркер пишет на строке ~330, DelegateTaskTool читает в лямбде-провайдере).
    mutable std::mutex m_activeMtx;

    // ID активного чата и клиента. Хранятся здесь, чтобы при делегировании
    // подзадачи в DelegateTaskTool субагент знал, в какой чат и какому клиенту
    // пробрасывать события UI (плашки subagent:*).
    std::queue<Events::ChatMessage> m_tasks;

    std::jthread                    m_worker;
    std::mutex                      m_tasksMtx;
    std::condition_variable         m_tasksCv;

};

} // namespace SHam::Systems
