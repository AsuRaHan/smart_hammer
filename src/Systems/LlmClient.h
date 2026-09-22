#pragma once

#include "Events/ChatEvents.h"
#include "Systems/ChatStore.h"
#include "Tools/ITool.h"
#include "Systems/McpClient.h"

#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace SHam::Systems {

// Настройки чат-модели. Читается из конфига в AgentSystem::Init и передаётся клиенту.
struct LlmConfig {
    bool         enabled      = false;
    std::string  base_url;
    std::string  api_key;
    std::string  model;
    std::string  system_prompt;
    int          timeout_sec  = 120;
    int          max_tokens   = 262144;
    double       temperature  = 0.7;
    int          max_tool_iterations = 30;
    // vision=true (по умолчанию) — картинки (data-URL / пути из истории) кладём
    // в промпт как multimodal content [{type:text},{type:image_url}].
    // vision=false — явно выключить: картинки игнорируются даже если модель умеет.
    bool         vision       = true;
};

// Клиент-обёртка над чат-моделью: SSE-стрим, парсинг чанков, цикл вызова инструментов.
//
// Всё, что раньше было в AgentSystem (EventBus, воркер, хранилище, RunToolCall),
// вынесено сюда — теперь это изолированный «LLM-движок», которому AgentSystem
// говорит только «сделай ответ по истории». UI-события (delta / tool_call /
// tool_result) клиент публикует через переданные хендлеры, финальный ChatResponse
// остаётся за AgentSystem.
class LlmClient {
public:
    // Единая схема инструментов (локальные + MCP), которую отдаём модели.
    struct ToolSpec {
        std::string    name;
        std::string    description;
        nlohmann::json parameters;
    };

    // UI-события. Все вызовы происходят с воркера клиента.
    using DeltaHandler      = std::function<void(const Events::ChatDelta&)>;
    using ToolCallHandler   = std::function<void(const Events::ChatToolCall&)>;
    using ToolResultHandler = std::function<void(const Events::ChatToolResult&)>;

    // cfg — настройки; tools — локальные тулы (ownership);
    // mcpClient — клиент MCP (по желанию): схема + выполнение;
    // stop — токен остановки воркера, чтобы прервать длинный стрим при Shutdown.
    LlmClient(const LlmConfig&               cfg,
              std::vector<std::shared_ptr<ITool>>&& tools,
              McpClient*                     mcpClient = nullptr,
              std::stop_token                stop = std::stop_token());

    // Присваивает обработчики UI-событий. Если какой-то не задан,
    // соответствующие события просто не публикуются.
    void SetHandlers(DeltaHandler, ToolCallHandler, ToolResultHandler);

    // Устанавливает atomic-флаг прерывания цикла инструментов (кнопка "Стоп" из UI).
    // Игнорирует повторные вызовы — флаг уже true. Возвращает предыдущее значение.
    bool SetAbort(bool value) { return m_abort.exchange(value, std::memory_order_acq_rel); }

    // Итоговый результат одного запроса (контракт Chat()).
    struct ThinkResult {
        std::string content;
        std::string reasoning;
        // Выполненные шаги инструментов: [{callId, name, arguments, result}].
        std::vector<StoredToolStep> tools;
        bool        isError = false;
    };

    // Единая точка входа: история + новый запрос пользователя.
    //
    // Контракт по `history`: она ДОЛЖНА уже содержать текущее сообщение
    // пользователя (`input.text`) как последний user-turn. Если history пуста
    // (или содержит только system), текст подставится автоматически — это
    // аварийный путь, основной сценарий — history с уже добавленным user-turn
    // (см. AgentSystem::HandleTask: AppendMessage -> Get -> Chat).
    //
    // Запускает SSE-стрим, выполняет tool_calls, повторяет до финального ответа.
    // Возвращает итоговый результат — AgentSystem сам добавляет сообщение в
    // хранилище и эмитит ChatResponse.
    ThinkResult Chat(const Events::ChatMessage&       input,
                     const std::vector<StoredMessage>& history);

    // Доступ к схемам инструментов (в основном для диагностики/тестов).
    std::vector<ToolSpec> ToolSpecs() const { return m_specs; }
    void SetStore(ChatStore* store) { m_store = store; }
private:
    // Типы внутренней обработки SSE (не часть публичного API).
    struct ToolCallAcc {
        std::string id;
        std::string name;
        std::string arguments;
    };
    struct SseAccumulator {
        std::map<int, ToolCallAcc> toolCalls;
    };

    LlmConfig                           m_cfg;
    std::vector<std::shared_ptr<ITool>> m_localTools;
    std::vector<ToolSpec>               m_specs;
    McpClient*                          m_mcp = nullptr;
    DeltaHandler                        m_onDelta      = nullptr;
    ToolCallHandler                     m_onToolCall   = nullptr;
    ToolResultHandler                   m_onToolResult = nullptr;
    std::stop_token                     m_stop;

    // Хранилище: из него читаем bytes картинок из истории (attachments → data-URL).
    ChatStore*                          m_store = nullptr;

    // Atomic-флаг прерывания цикла инструментов по событию "Стоп" из UI.
    // Устанавливается AgentSystem при обработке ChatStop, читается воркером между шагами tool-loop.
    std::atomic<bool>                   m_abort{false};


    bool ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
                      int& port, std::string& pathPrefix) const;

    // Один проход по m_localTools: возвращает указатель или nullptr.
    ITool* FindLocalTool(const std::string& name) const;

    std::string ExecuteToolCall(const Events::ChatMessage& ev, const std::string& callId,
                                const std::string& name, const std::string& arguments);

    // Чистое исполнение уже найденного инструмента (без UI, без поиска).
    std::string ExecuteRawTool(ITool& tool, const nlohmann::json& args);

    // Выполнение инструмента: эмитит tool_call/tool_result (UI), локальный (приоритет) → MCP.
    // step — выходной параметр: сюда кладётся [{callId, name, arguments, result}] для сохранения в историю.
    std::string ExecuteToolCall(const Events::ChatMessage& ev, const std::string& callId,
                                const std::string& name, const std::string& arguments,
                                StoredToolStep& step);

    void ConsumeSse(std::string& buffer,
                    SseAccumulator& acc,
                    const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta);
};

} // namespace SHam::Systems