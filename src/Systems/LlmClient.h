#pragma once

#include "Events/ChatEvents.h"
#include "Systems/ChatStore.h"
#include "Tools/ITool.h"
#include "Systems/ContextMeter.h"
#include "Systems/McpClient.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace SHam::Systems {

struct LlmConfig {
    bool         enabled      = false;
    std::string  base_url;
    std::string  api_key;
    std::string  model;
    std::string  system_prompt;
    int          timeout_sec  = 120;
    int          max_tokens   = 262144;
    double       temperature  = 0.7;

    int          top_k         = 40;
    double       top_p         = 0.95;
    double       min_p         = 0.05;
    double       repeat_penalty = 1.0;
    double       presence_penalty = 0.0;
    double       frequency_penalty = 0.0;
    int          seed          = -1;
    int          repeat_last_n = 64;

    int          max_tool_iterations = 30;
    bool         vision       = true;

    int          n_ctx        = 262144;
    int          safety_margin = 4000;
    int          recent_tool_results_full = 6;
};

class LlmClient {
public:
    struct ToolSpec {
        std::string    name;
        std::string    description;
        nlohmann::json parameters;
    };

    using DeltaHandler      = std::function<void(const Events::ChatDelta&)>;
    using ToolCallHandler   = std::function<void(const Events::ChatToolCall&)>;
    using ToolResultHandler = std::function<void(const Events::ChatToolResult&)>;

    LlmClient(const LlmConfig&                       cfg,
              std::vector<std::shared_ptr<ITool>>&&  tools,
              std::vector<std::unique_ptr<McpClient>> mcpClients = {},
              std::stop_token                        stop       = std::stop_token());

    void SetHandlers(DeltaHandler, ToolCallHandler, ToolResultHandler);

    bool SetAbort(bool value) { return m_abort.exchange(value, std::memory_order_acq_rel); }

    struct ThinkResult {
        std::string                 content;
        std::string                 reasoning;
        std::vector<StoredToolStep> tools;
        bool                        isError = false;
    };

    ThinkResult Chat(const Events::ChatMessage&       input,
                     const std::vector<StoredMessage>& history);

    std::vector<ToolSpec> ToolSpecs() const { return m_specs; }

    std::size_t GetMcpServersCount() const { return m_mcp.size(); }

    // FIX: раньше возвращал ссылку на static thread_local вектор, который
    // НЕ очищался перед заполнением — при повторном вызове копились дубликаты.
    // Теперь возвращаем по значению — проще и безопаснее.
    std::vector<std::string> ServerIds() const {
        std::vector<std::string> ids;
        ids.reserve(m_mcp.size());
        for (const auto& c : m_mcp)
            if (c) ids.push_back(c->GetServerId());
        return ids;
    }

    void SetStore(ChatStore* store) { m_store = store; }

    // ── ContextMeter (Usage widget) ────────────────────────────────────────
    // Токены текущего промпта / заполнение окна модели. UI опрашивает
    // GetUsage() между ходами, чтобы рисовать полоску «84.04K / 262.14K».
    ContextUsage GetUsage(const Events::ChatMessage&       input,
                          const std::vector<StoredMessage>& history) const;

    // Точное число токенов полного промпта (system + история + input).
    // 0, если считать не удалось (ошибка связи/парсинга/сервер).
    int CountPromptTokens(const Events::ChatMessage&       input,
                          const std::vector<StoredMessage>& history) const;

private:
    struct ToolCallAcc {
        std::string id;
        std::string name;
        std::string arguments;
    };
    struct SseAccumulator {
        std::map<int, ToolCallAcc> toolCalls;
    };

    bool ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
                      int& port, std::string& pathPrefix) const;

    nlohmann::json BuildMessages(const Events::ChatMessage&       input,
                                 const std::vector<StoredMessage>& history) const;
    nlohmann::json BuildToolsArray() const;
    std::vector<std::string> ResolveImageUrls(const StoredMessage&        m,
                                              const Events::ChatMessage&  input,
                                              bool                        isCurrentTurn) const;

    ITool* FindLocalTool(const std::string& name) const;

    std::string ExecuteToolCall(const Events::ChatMessage& ev,
                                const std::string&         callId,
                                const std::string&         name,
                                const std::string&         arguments,
                                StoredToolStep&            step);

    // FIX: `collected` — накопительный за весь turn (для ThinkResult).
    // В ChatStore сохраняется ТОЛЬКО текущая итерация (см. iterSteps в .cpp).
    bool ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
                                      const SseAccumulator&        acc,
                                      const std::string&           iterContent,
                                      std::vector<StoredToolStep>& collected,
                                      nlohmann::json&              messages);

    void ConsumeSse(std::string& buffer,
                    SseAccumulator& acc,
                    const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta);

    LlmConfig                               m_cfg;
    std::vector<std::shared_ptr<ITool>>     m_localTools;
    std::vector<ToolSpec>                   m_specs;
    std::vector<std::unique_ptr<McpClient>> m_mcp;
    DeltaHandler                            m_onDelta      = nullptr;
    ToolCallHandler                         m_onToolCall   = nullptr;
    ToolResultHandler                       m_onToolResult = nullptr;
    std::stop_token                         m_stop;
    ChatStore*                              m_store = nullptr;

    std::atomic<bool> m_abort{false};

    // ── ContextMeter: окно модели (Usage widget).
    // Точные токены промпта считает LlmClient::CountPromptTokens через
    // /v1/chat/completions (llama.cpp не реализовал /v1/tokenize → 404).
    // Здесь: n_ctx (окно), safety_margin (запас), MaxTokens() (лимит тримминга).
    ContextMeter m_contextMeter;

    // ── диагностика (только логи, не влияет на логику) ────────────────
    int m_toolsExecutedThisTurn = 0;   // tool-вызовов, реально выполненных в текущем turn (reset в Chat())

    // Детект зацикливания: "name|arguments" -> счётчик за текущий turn.
    // Сбрасывается РОВНО ОДИН РАЗ в начале Chat() (было — внутри цикла итераций).
    std::unordered_map<std::string, int> m_toolCallRepeats;
};

} // namespace SHam::Systems