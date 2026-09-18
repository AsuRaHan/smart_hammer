#pragma once

#include "Core/System.h"
#include "Core/EventBus.h"
#include "Events/ChatEvents.h"
#include "Systems/ChatStore.h"

#include <condition_variable>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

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
    // Ставит задачу в очередь worker'а.
    void OnChatMessage(const Events::ChatMessage& ev);

    // Главный цикл воркера. Обрабатывает задачи по одной.
    void WorkerLoop(std::stop_token st);

    // Обработка одной задачи.
    void HandleTask(const Events::ChatMessage& ev);

    // Запрос к LLM со стримингом.
    // Возвращает финальный текст или сообщение об ошибке (isError).
    // Возвращает полный сгенерированный текст.
    // Если произошла ошибка — isError = true, а возвращённая строка содержит
    // человекочитаемое сообщение об ошибке.
    std::string ThinkStreaming(const Events::ChatMessage& ev,
                            const std::vector<StoredMessage>& history,
                            bool& isError);

    // Парсер SSE-строки из потока ответа LLM.
    void ProcessSSEChunk(const char* data, std::size_t len,
                         const std::string& clientId,
                         std::string& buffer);

    Core::EventBus*       m_events   = nullptr;
    Core::EventBus::Token m_subToken = 0;

    // --- Worker ---
    std::jthread                    m_worker;
    std::mutex                      m_tasksMtx;
    std::condition_variable         m_tasksCv;
    std::queue<Events::ChatMessage> m_tasks;

    // --- Параметры LLM ---
    bool        m_llmEnabled   = false;
    std::string m_baseUrl;
    std::string m_apiKey;
    std::string m_model;
    std::string m_systemPrompt;
    int         m_timeoutSec   = 120;
    int         m_maxTokens    = 2048;
    double      m_temperature  = 0.7;
    ChatStore* m_store = nullptr;
};

} // namespace SHam::Systems