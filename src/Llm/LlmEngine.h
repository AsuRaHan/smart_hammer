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

#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace SHam::Llm {

// Конфигурация нового слоя. Расширяет Systems::LlmConfig полями,
// которых там нет (backend, endpoint, auth).
struct EngineConfig {
    // Тип бэкенда: "openai" | "anthropic" | "generic".
    std::string backend = "openai";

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
};

} // namespace SHam::Llm
