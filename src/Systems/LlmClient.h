#pragma once

#include "Events/ChatEvents.h"
#include "Systems/ChatStore.h"
#include "Tools/ITool.h"
#include "Systems/McpClient.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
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

    // --- Параметры сэмплирования (JSON-ключи == официальные ключи llama-server).
    //     top_k=0/top_p=1.0/min_p=0.0 → соответствующий sampler отключён, как в README.
    int          top_k         = 40;
    double       top_p         = 0.95;
    double       min_p         = 0.05;
    double       repeat_penalty = 1.0;
    double       presence_penalty = 0.0;
    double       frequency_penalty = 0.0;
    int          seed          = -1;   // -1 = случайный (LLAMA_DEFAULT_SEED)
    int          repeat_last_n = 64;

    int          max_tool_iterations = 30;
    bool         vision       = true;

    // Реальный размер контекста сервера (n_ctx в llama-server).
    // Должен совпадать с --ctx-size в .bat файле.
    int          n_ctx        = 262144;
    // Запас на неточность оценки (в токенах).
    // 2000-4000 обычно хватает.
    int          safety_margin = 4000;
    // Сколько последних tool-результатов хранить в полном виде.
    // Всё, что старше — сжимается в заглушку.
    int recent_tool_results_full = 6;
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

    LlmClient(const LlmConfig&                     cfg,
              std::vector<std::shared_ptr<ITool>>&& tools,
              std::vector<std::unique_ptr<McpClient>>       mcpClients = {},
              std::stop_token                       stop      = std::stop_token());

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
    const std::vector<std::string>& ServerIds() const { static thread_local std::vector<std::string> ids; for (auto& c : m_mcp) ids.push_back(c->GetServerId()); return ids; }

    void SetStore(ChatStore* store) { m_store = store; }

private:
    struct ToolCallAcc {
        std::string id;
        std::string name;
        std::string arguments;
    };
    struct SseAccumulator {
        std::map<int, ToolCallAcc> toolCalls;
    };

    // --- setup ---
    bool ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
                      int& port, std::string& pathPrefix) const;

    // --- message / tool building ---
    nlohmann::json BuildMessages(const Events::ChatMessage&       input,
                                 const std::vector<StoredMessage>& history) const;
    nlohmann::json BuildToolsArray() const;
    std::vector<std::string> ResolveImageUrls(const StoredMessage&        m,
                                              const Events::ChatMessage&  input,
                                              bool                        isCurrentTurn) const;

    // --- tools ---
    ITool* FindLocalTool(const std::string& name) const;

    // Эмитит tool_call/tool_result, исполняет (local → MCP), заполняет step.
    std::string ExecuteToolCall(const Events::ChatMessage& ev,
                                const std::string&         callId,
                                const std::string&         name,
                                const std::string&         arguments,
                                StoredToolStep&            step);

    // Обрабатывает tool_calls одной итерации: assistant-сообщение + результаты.
    // Возвращает false, если был запрошен abort и цикл надо прервать.
    bool ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
                                      const SseAccumulator&        acc,
                                      const std::string&           iterContent,
                                      std::vector<StoredToolStep>& collected,
                                      nlohmann::json&              messages);

    // --- streaming ---
    void ConsumeSse(std::string& buffer,
                    SseAccumulator& acc,
                    const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta);

    LlmConfig                           m_cfg;
    std::vector<std::shared_ptr<ITool>> m_localTools;
    std::vector<ToolSpec>               m_specs;
    std::vector<std::unique_ptr<McpClient>>   m_mcp;      // клиенты по порядку подключения
    DeltaHandler                        m_onDelta      = nullptr;
    ToolCallHandler                     m_onToolCall   = nullptr;
    ToolResultHandler                   m_onToolResult = nullptr;
    std::stop_token                     m_stop;
    ChatStore*                          m_store = nullptr;

    std::atomic<bool>                   m_abort{false};

    // Точное число prompt_tokens из последнего успешного ответа сервера.
    // Обновляется в ConsumeSse, когда приходит usage.
    // Используется для оценки оставшегося бюджета.
    std::atomic<std::size_t> m_lastPromptTokens{0};
        // Детект зацикливания: сколько раз подряд вызывался один и тот же
    // инструмент с одинаковыми аргументами. Ключ: "name|arguments".
    // Сбрасывается в начале каждого turn'а (в Chat).
    std::unordered_map<std::string, int> m_toolCallRepeats;
};

} // namespace SHam::Systems