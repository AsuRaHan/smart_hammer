#pragma once

#include "Events/ChatEvents.h"
#include "Systems/LlmClient.h"          // LlmConfig + ITool + McpClient + ChatStore (через него)
#include "Systems/Tools/ITool.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace SHam::Systems {

// ============================================================================
// Типы-помощники агентного цикла. Объявлены на уровне namespace (не внутри
// класса ChatHelper), чтобы в .cpp их можно было писать без квалификации.
// ============================================================================

// --- Делегат: выполнить tool_call и вернуть строку результата. ---
//     LlmClient подставляет здесь ExecuteToolCall(...) из своего контекста,
//     который сам эмитит события ChatToolCall/ChatToolResult.
using ChatToolExecutor = std::function<std::string(
    const Events::ChatMessage&,
    const std::string& id,
    const std::string& name,
    const std::string& arguments)>;

// --- Входная схема инструмента (уже готова в конструкторе). ---
struct ToolSchema {
    std::string    name;
    std::string    description;
    nlohmann::json parameters;
};

// --- Накапливаемый tool_call из стрима модели. ---
struct ToolCallAcc {
    std::string id;
    std::string name;
    std::string arguments;
};

// --- Итог ОДНОГО поворота модели (одного POST + SSE). ---
enum class StepStatus { ToolCalls, Final, Error };

struct ChatStep {
    StepStatus  status = StepStatus::Error;
    bool        isError = false;
    std::string content;
    std::string reasoning;
    bool        aborted = false;
};

// --- Итог полного агентного цикла (Run). ---
struct ChatRunResult {
    bool        isError = false;
    bool        aborted = false;
    std::string content;
    std::string reasoning;
};

// ============================================================================
// ChatHelper  —  инкапсулирует всю агентную логику (бывшую LlmClient::Chat).
// Сам Chat в LlmClient стал лишь фасадом: m_chatHelper.Run(...).
// ============================================================================
class ChatHelper {
public:
    // --- Колбэки UI. Все вызываются с воркера LlmClient. ---
    using OnDelta      = std::function<void(const Events::ChatDelta&, Events::DeltaKind)>;
    using OnToolCall   = std::function<void(const Events::ChatToolCall&)>;
    using OnToolResult = std::function<void(const Events::ChatToolResult&)>;

    ChatHelper(const LlmConfig& cfg,
               std::vector<std::shared_ptr<ITool>>&& tools,
               McpClient* mcpClient,
               OnDelta        onDelta      = nullptr,
               OnToolCall     onToolCall   = nullptr,
               OnToolResult   onToolResult = nullptr,
               std::stop_token stop        = std::stop_token{},
               ChatToolExecutor execTool   = nullptr);

    void SetOnDelta(OnDelta onDelta);

    // --- Полный агентный цикл: setup + стрим-петля с tool calls. ---
    ChatRunResult Run(const Events::ChatMessage&       input,
                      const std::vector<StoredMessage>& history);

    // --- Безопасный эхо-режим (LLM выключен в конфиге). ---
    static ChatRunResult Echo(const Events::ChatMessage& input);

    // --- Мелкие шаги. ---

    bool ParseBaseUrl(const std::string& url,
                      std::string& scheme, std::string& host,
                      int& port, std::string& pathPrefix) const;

    void BuildHttpClient(const std::string& scheme,
                         const std::string& host, int port,
                         httplib::Client& cli,
                         httplib::Headers& headers) const;

    void PrepareRequest(const std::string& systemPrompt,
                        const std::vector<StoredMessage>& history,
                        const std::string& userText,
                        std::vector<nlohmann::json>& messages,
                        nlohmann::json& toolsArray) const;

    httplib::Result PostStream(httplib::Client& cli,
                               const httplib::Headers& headers,
                               const std::string& url,
                               const nlohmann::json& body,
                               std::function<bool(const char*, std::size_t)> receiver) const;

    StepStatus CheckResponse(const httplib::Result& res,
                             std::string& errContent) const;

    void ConsumeSse(std::string& buffer,
                    std::vector<ToolCallAcc>& acc,
                    const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta) const;

    void ExecuteCalls(const Events::ChatMessage& input,
                      const std::vector<ToolCallAcc>& calls,
                      const ChatToolExecutor& execTool,
                      std::string& iterContent,
                      std::string& iterReasoning,
                      nlohmann::json& assistantMsg,
                      std::vector<nlohmann::json>& historyAdditions) const;

    static ChatRunResult MakeFinal(const std::string& content,
                                   const std::string& reasoning);

private:
    nlohmann::json BuildToolSchemas() const;

    LlmConfig                           m_cfg;
    std::vector<std::shared_ptr<ITool>> m_localTools;
    McpClient*                          m_mcp          = nullptr;
    std::vector<ToolSchema>             m_schemas;
    OnDelta                             m_onDelta      = nullptr;
    OnToolCall                          m_onToolCall   = nullptr;
    OnToolResult                        m_onToolResult = nullptr;
    std::stop_token                     m_stop;
    ChatToolExecutor                    m_toolExec;
};

} // namespace SHam::Systems