#pragma once

#include "Events/ChatEvents.h"
#include "Llm/ContextBudget.h"
#include "Llm/LlmBackend.h"
#include "Llm/LlmTypes.h"
#include "Llm/LoopDetector.h"
#include "Llm/MessageAssembler.h"
#include "Llm/ToolExecutor.h"
#include "Llm/ToolRegistry.h"
#include "Systems/ChatStore.h"
#include "Systems/McpClient.h"
#include "RepoMap/RepoMap.h"
#include "Tools/ITool.h"

#include <atomic>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <stop_token>
#include <string>
#include <vector>

namespace SHam::Llm {

// Причины, по которым HTTP-стрим был оборван (false → прерывание потока).
enum class StopReason { None, UserAbort, StreamError, Loop, ReasoningOverflow };

using Systems::ChatStore;
using Systems::StoredMessage;
using Systems::StoredToolStep;
using Systems::ITool;
using Systems::McpClient;

struct EngineConfig {
    std::string backend = "openai";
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
    int         maxToolIterations = 1000;
    bool        loopDetectorEnabled = true;
    int         maxReasoningChars  = 6000;
    bool        reasoningOverflowEnabled = true;   // включить механизм ограничения размышлений
    int         reasoningOverflowMaxCount = 3;     // максимальное количество подряд. перенесён в конфиг
    bool        vision = true;
    int         nCtx = 262144;
    int         safetyMargin = 4000;
    int         recentToolResultsFull = 6;
    bool        cachePrompt = true;   // LLM-совместимый флаг cache_prompt
    int         idSlot = -1;          // слот KV-кэша (-1 = не передавать)
    bool        contextEconomy = true; // включает экономайзер контекста
};

class LlmEngine {
public:
    using DeltaHandler      = std::function<void(const Events::ChatDelta&)>;
    using ToolCallHandler   = std::function<void(const Events::ChatToolCall&)>;
    using ToolResultHandler = std::function<void(const Events::ChatToolResult&)>;
    using UsageHandler      = std::function<void(const Events::ChatUsage&)>;

    LlmEngine(const EngineConfig&                    cfg,
              std::unique_ptr<LlmBackend>             backend,
              std::vector<std::shared_ptr<ITool>>&&   tools,
              std::vector<std::unique_ptr<McpClient>> mcpClients = {},
              std::stop_token                         stop = std::stop_token(),
              std::vector<std::string>                 requireApproval = {});

    void SetHandlers(DeltaHandler, ToolCallHandler, ToolResultHandler);
    void SetUsageHandler(UsageHandler handler);
    void SetStore(ChatStore* store) { m_store = store; }
    bool SetAbort(bool value);
    bool IsAborted() const;

    struct ThinkResult {
        std::string                 content;
        std::string                 reasoning;
        std::vector<StoredToolStep> tools;
        bool                        isError = false;
    };

    ThinkResult Chat(const Events::ChatMessage&       input,
                     const std::vector<StoredMessage>& history);

    std::vector<ToolSpec> ToolSpecs() const;
    std::vector<ToolEntry> AllToolEntries() const;
    std::size_t McpServersCount() const;
    std::vector<std::string> ServerIds() const;

    // Доступ к ToolRegistry (не владение — только пересылка вызовов фильтрации).
    ToolRegistry& Registry() { return m_registry; }
    const ToolRegistry& Registry() const { return m_registry; }

    // Динамическая фильтрация схем (Tool Search / Lazy Tool Loading).
    void SetDefaultEnabled(const std::vector<std::string>& names);
    void ResetToDefault();
    std::vector<std::string> EnableTools(const std::vector<std::string>& names);
    std::vector<std::string> DisableTools(const std::vector<std::string>& names);
    std::string ListToolsSummary() const;
    bool IsToolEnabled(const std::string& name) const;
    void InvalidateRepoMap();

    TokenCount GetUsage(const Events::ChatMessage&       input,
                        const std::vector<StoredMessage>& history) const;

    const EngineConfig& Config() const { return m_cfg; }

    TokenCount EstimateUsage(const Events::ChatMessage&       input,
                             const std::vector<StoredMessage>& history) const;

    Request BuildRequest(const Events::ChatMessage&       input,
                         const std::vector<StoredMessage>& history) const;

    static std::string Preview(const std::string& s, std::size_t n = 320);

    bool ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
                                      const std::vector<ToolCallDelta>& acc,
                                      const std::string&           iterContent,
                                      const std::string&           iterReasoning,
                                      std::vector<StoredToolStep>& collected,
                                      nlohmann::json&              messages);

private:
    EngineConfig                             m_cfg;
    std::unique_ptr<LlmBackend>              m_backend;
    ToolRegistry                             m_registry;
    std::unique_ptr<ToolExecutor>            m_executor;
    std::vector<std::string>                 m_requireApproval;
    ChatStore*                               m_store = nullptr;

    DeltaHandler      m_onDelta      = nullptr;
    ToolCallHandler   m_onToolCall   = nullptr;
    ToolResultHandler m_onToolResult = nullptr;
    UsageHandler      m_onUsage      = nullptr;
    std::stop_token   m_stop;
    std::atomic<bool> m_abort{false};

    LoopDetector      m_loopDetector;
    Systems::RepoMap::RepoMap m_repoMap;
};

} // namespace SHam::Llm