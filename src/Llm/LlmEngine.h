#pragma once

// ============================================================================
// LlmEngine.h — оркестратор нового LLM-слоя.
//
// Живёт ПАРАЛЛЕЛЬНО Systems::LlmClient: старый класс не трогаем и не
// удаляем. У LlmEngine тот же публичный API, поэтому AgentSystem сможет
// переключиться одной строкой (через флаг в конфиге).
//
// Состав: LlmBackend (протокол) + MessageAssembler + ContextBudget +
//         ToolRegistry + ToolExecutor + SseParser.
//
// TODO(impl): перенести цикл LlmClient::Chat (итерации tool-call'ов,
//             сборка messages по итерациям, сохранение в ChatStore).
// TODO(impl): сохранить ThinkResult {content, reasoning, tools, isError}.
// TODO(impl): GetUsage() должен давать ТОТ ЖЕ результат, что LlmClient.
// TODO(impl): ключевой тест — одинаковый JSON запроса у LlmClient и
//             LlmEngine на одном входе.
// ============================================================================

#include "Events/ChatEvents.h"
#include "Llm/ContextBudget.h"
#include "Llm/LlmBackend.h"
#include "Llm/LlmTypes.h"
#include "Llm/MessageAssembler.h"
#include "Llm/ToolExecutor.h"
#include "Llm/ToolRegistry.h"
#include "Systems/ChatStore.h"
#include "Systems/McpClient.h"
#include "Tools/ITool.h"

#include <memory>
#include <nlohmann/json.hpp>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam::Llm {

// Типы из ChatStore живут в namespace SHam::Systems, но LlmEngine использует
// их как свои собственные (StoredMessage, StoredToolStep, ChatStore).
using Systems::ChatStore;
using Systems::StoredMessage;
using Systems::StoredToolStep;

// Конфигурация нового слоя. Расширяет Systems::LlmConfig полями,
// которых там нет (backend, endpoint, auth).
struct EngineConfig {
    // Тип бэкенда: "openai" | "anthropic" | "generic".
    std::string backend = "openai";
    // false — режим «эхо» (без сети), как у LlmClient при disabled.
    bool enabled = true;

    Endpoint   endpoint;
    std::string model;
    std::string apiKey;

    std::string systemPrompt;
    int         timeoutSec = 120;
    int         maxTokens  = 262144;
    double      temperature = 0.7;

    int         topK = 40;
    double      topP = 0.95;
    double      minP = 0.05;
    double      repeatPenalty = 1.0;
    double      presencePenalty = 0.0;
    double      frequencyPenalty = 0.0;
    int         seed = -1;
    int         repeatLastN = 64;

    int         maxToolIterations = 30;
    bool        vision = true;

    int         nCtx = 262144;
    int         safetyMargin = 4000;
    int         recentToolResultsFull = 6;
};

class LlmEngine {
public:
    using DeltaHandler      = std::function<void(const Events::ChatDelta&)>;
    using ToolCallHandler   = std::function<void(const Events::ChatToolCall&)>;
    using ToolResultHandler = std::function<void(const Events::ChatToolResult&)>;

    LlmEngine(const EngineConfig&                    cfg,
              std::unique_ptr<LlmBackend>             backend,
              std::vector<std::shared_ptr<class ITool>>&& tools,
              std::vector<std::unique_ptr<class McpClient>> mcpClients = {},
              std::stop_token                         stop = std::stop_token());

    void SetHandlers(DeltaHandler, ToolCallHandler, ToolResultHandler);
    void SetStore(ChatStore* store) { m_store = store; }

    bool SetAbort(bool value);

    struct ThinkResult {
        std::string                 content;
        std::string                 reasoning;
        std::vector<StoredToolStep> tools;
        bool                        isError = false;
    };

    ThinkResult Chat(const Events::ChatMessage&       input,
                     const std::vector<StoredMessage>& history);

    std::vector<ToolSpec> ToolSpecs() const;
    std::size_t McpServersCount() const;
    std::vector<std::string> ServerIds() const;

    // Заполнение окна модели — для виджета Usage.
    TokenCount GetUsage(const Events::ChatMessage&       input,
                        const std::vector<StoredMessage>& history) const;

    // Собрать Request из history + input одним проходом (budget + messages + tools).
    Request BuildRequest(const Events::ChatMessage&       input,
                         const std::vector<StoredMessage>& history) const;

    // Короткий превью строки для логов.
    static std::string Preview(const std::string& s, std::size_t n = 320);

    // Выполнить tool_call'ы одной итерации: построить assistant(tool_calls),
    // выполнить вызовы через ToolExecutor, сохранить в ChatStore (текущая итерация).
    bool ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
                                      const std::vector<ToolCallDelta>& acc,
                                      const std::string&           iterContent,
                                      std::vector<StoredToolStep>& collected,
                                      nlohmann::json&              messages);

private:
    EngineConfig                             m_cfg;
    std::unique_ptr<LlmBackend>              m_backend;
    ToolRegistry                              m_registry;
    std::unique_ptr<ToolExecutor>             m_executor;
    ChatStore*                                m_store = nullptr;

    DeltaHandler      m_onDelta      = nullptr;
    ToolCallHandler   m_onToolCall   = nullptr;
    ToolResultHandler m_onToolResult = nullptr;
    std::stop_token   m_stop;
    bool              m_abort = false;

    // Детект зацикливания: "name|arguments" -> счётчик за текущий turn.
    // Сбрасывается РОВНО ОДИН РАЗ в начале Chat() (сразу после BuildRequest).
    std::unordered_map<std::string, int> m_toolCallRepeats;
};

} // namespace SHam::Llm
