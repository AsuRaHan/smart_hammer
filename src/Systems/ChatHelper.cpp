#include "Systems/ChatHelper.h"

#include <spdlog/spdlog.h>

#include <exception>
#include <utility>

namespace SHam::Systems {

// ============================================================================
// Конструктор: собираем единый набор инструментов (локальные → MCP) и хендлеры.
// ============================================================================
ChatHelper::ChatHelper(const LlmConfig& cfg,
                       std::vector<std::shared_ptr<ITool>>&& tools,
                       McpClient* mcpClient,
                       OnDelta        onDelta,
                       OnToolCall     onToolCall,
                       OnToolResult   onToolResult,
                       std::stop_token stop,
                       ChatToolExecutor execTool)
    : m_cfg(cfg),
      m_localTools(std::move(tools)),
      m_mcp(mcpClient),
      m_onDelta(std::move(onDelta)),
      m_onToolCall(std::move(onToolCall)),
      m_onToolResult(std::move(onToolResult)),
      m_stop(stop),
      m_toolExec(std::move(execTool)) {

    // Объединённая схема: локальные (приоритет) → MCP.
    for (const auto& t : m_localTools)
        m_schemas.push_back({t->getName(), t->getDescription(), t->getParameters()});
    if (m_mcp)
        for (const auto& t : m_mcp->GetTools())
            m_schemas.push_back({t.name, t.description, t.input_schema});
}

void ChatHelper::SetOnDelta(OnDelta onDelta) { m_onDelta = std::move(onDelta); }

// ============================================================================
// Echo — безопасный режим, если LLM выключен в конфиге.
// ============================================================================
ChatRunResult ChatHelper::Echo(const Events::ChatMessage& input) {
    ChatRunResult r;
    r.content = "Эхо от SHam: " + input.text;
    return r;
}

// ============================================================================
// ParseBaseUrl — разбирает base_url на scheme://host:port[/pathPrefix].
// ============================================================================
bool ChatHelper::ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
                              int& port, std::string& pathPrefix) const {
    scheme = "http";
    host.clear();
    port = 80;
    pathPrefix.clear();

    std::string u = url;
    if (auto p = u.find("://"); p != std::string::npos) {
        scheme = u.substr(0, p);
        u = u.substr(p + 3);
    }
    if (auto s = u.find('/'); s != std::string::npos) {
        pathPrefix = u.substr(s);
        u = u.substr(0, s);
    }
    if (auto c = u.find(':'); c != std::string::npos) {
        host = u.substr(0, c);
        try {
            port = std::stoi(u.substr(c + 1));
        } catch (...) {
            return false;
        }
    } else {
        host = u;
        port = (scheme == "https") ? 443 : 80;
    }
    return !host.empty();
}

// ============================================================================
// BuildHttpClient — httplib::Client с таймаутами + заголовки.
// ============================================================================
void ChatHelper::BuildHttpClient(const std::string& /*scheme*/,
                                 const std::string& /*host*/, int /*port*/,
                                 httplib::Client& cli,
                                 httplib::Headers& headers) const {
    cli.set_connection_timeout(10, 0);
    cli.set_read_timeout(m_cfg.timeout_sec, 0);
    cli.set_write_timeout(30, 0);

    headers.emplace("Accept", "text/event-stream");
    if (!m_cfg.api_key.empty())
        headers.emplace("Authorization", "Bearer " + m_cfg.api_key);
}

// ============================================================================
// PrepareRequest — история сообщений + инструменты в виде JSON для запроса.
// ============================================================================
void ChatHelper::PrepareRequest(const std::string& /*systemPrompt*/,
                                const std::vector<StoredMessage>& history,
                                const std::string& userText,
                                std::vector<nlohmann::json>& messages,
                                nlohmann::json& toolsArray) const {
    messages.clear();
    if (!m_cfg.system_prompt.empty())
        messages.push_back({{"role", "system"}, {"content", m_cfg.system_prompt}});

    for (const auto& m : history) {
        if (m.role != "user" && m.role != "assistant" && m.role != "system") continue;
        messages.push_back({{"role", m.role}, {"content", m.content}});
    }
    // Аварийный путь: history без user-turn (см. контракт Chat).
    if (messages.empty() ||
        (messages.size() == 1 && messages[0].value("role", "") == "system"))
        messages.push_back({{"role", "user"}, {"content", userText}});

    toolsArray = BuildToolSchemas();
}

// ============================================================================
// BuildToolSchemas — описания инструментов (локальные + MCP) → tools array.
// ============================================================================
nlohmann::json ChatHelper::BuildToolSchemas() const {
    nlohmann::json tools_array = nlohmann::json::array();
    for (const auto& def : m_schemas) {
        tools_array.push_back({
            {"type", "function"},
            {"function", {
                {"name",        def.name},
                {"description", def.description},
                {"parameters",  def.parameters}
            }}
        });
    }
    return tools_array;
}

// ============================================================================
// PostStream — POST стрим-запрос к /v1/chat/completions, приём чанков.
// Client::Post не const — cli принимаем по не-const ссылке.
// ============================================================================
httplib::Result ChatHelper::PostStream(httplib::Client& cli,
                                       const httplib::Headers& headers,
                                       const std::string& url,
                                       const nlohmann::json& body,
                                       std::function<bool(const char*, std::size_t)> receiver) const {
    spdlog::debug("[ChatHelper] POST {} body={}B stream=true ->", url, body.dump().size());
    return cli.Post(url, headers, body.dump(), "application/json", receiver);
}

// ============================================================================
// CheckResponse — проверить httplib::Result (соединение + HTTP-статус).
// ============================================================================
StepStatus ChatHelper::CheckResponse(const httplib::Result& res,
                                     std::string& errContent) const {
    if (!res) {
        errContent = std::string("Ошибка связи с моделью: ") + httplib::to_string(res.error());
        return StepStatus::Error;
    }
    if (res->status != 200) {
        errContent = "Модель вернула HTTP " + std::to_string(res->status)
                     + ": " + res->body.substr(0, 300);
        return StepStatus::Error;
    }
    return StepStatus::Final;   // "ok, ответ получен, разбирай"
}

// ============================================================================
// ConsumeSse — разбор блока сырых байт SSE: data:, JSON-чанки,
// аккумуляция tool_calls (параметры инструмента модель строит сама).
// ============================================================================
void ChatHelper::ConsumeSse(std::string& buffer, std::vector<ToolCallAcc>& acc,
                            const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta) const {
    std::size_t pos;
    while ((pos = buffer.find('\n')) != std::string::npos) {
        std::string line = buffer.substr(0, pos);
        buffer.erase(0, pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line.rfind("data:", 0) != 0) continue;

        std::string payload = line.substr(5);
        if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);
        spdlog::trace("[ChatHelper] SSE data: {} (size={})", payload, payload.size());

        // [DONE] — просто пропускаем: соединение всё равно закроет сервер,
        // ContentReceiver продолжает читать до EOF (иначе httplib даст Canceled).
        if (payload == "[DONE]") continue;

        try {
            auto j = nlohmann::json::parse(payload);
            if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty()) continue;

            const auto& delta = j["choices"][0].value("delta", nlohmann::json::object());
            if (!delta.is_object()) continue;

            if (delta.contains("content") && delta["content"].is_string()) {
                emitDelta(delta["content"].get<std::string>(), Events::DeltaKind::Content);
            } else if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string()) {
                emitDelta(delta["reasoning_content"].get<std::string>(), Events::DeltaKind::Reasoning);
            } else if (delta.contains("reasoning") && delta["reasoning"].is_string()) {
                emitDelta(delta["reasoning"].get<std::string>(), Events::DeltaKind::Reasoning);
            }

            if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                for (const auto& tc : delta["tool_calls"]) {
                    const int idx = tc.value("index", 0);
                    if (idx < 0) continue;
                    if (acc.size() <= static_cast<std::size_t>(idx))
                        acc.resize(static_cast<std::size_t>(idx) + 1);
                    auto& a = acc[static_cast<std::size_t>(idx)];

                    if (tc.contains("id") && tc["id"].is_string())
                        a.id = tc["id"].get<std::string>();

                    if (tc.contains("function") && tc["function"].is_object()) {
                        const auto& fn = tc["function"];
                        if (fn.contains("name") && fn["name"].is_string())
                            a.name = fn["name"].get<std::string>();

                        // Аргументы: склеиваем по чанкам. OpenAI присылает строку,
                        // некоторые серверы — объект/массив; нормализуем к строке.
                        if (fn.contains("arguments")) {
                            const auto& argVal = fn["arguments"];
                            if (argVal.is_string()) {
                                a.arguments += argVal.get<std::string>();
                            } else if (argVal.is_object() || argVal.is_array()) {
                                a.arguments += argVal.dump();
                            }
                        }
                    }
                }
            }
        } catch (const std::exception& e) {
            spdlog::debug("[ChatHelper] SSE parse skip: {} | '{}'", e.what(), payload.substr(0, 200));
        }
    }
}

// ============================================================================
// ExecuteCalls — выполнить tool_calls: запустить инструменты, собрать
// assistantMsg + историю, накопить текст/reasoning итерации.
// ============================================================================
void ChatHelper::ExecuteCalls(const Events::ChatMessage& input,
                              const std::vector<ToolCallAcc>& calls,
                              const ChatToolExecutor& execTool,
                              std::string& iterContent,
                              std::string& iterReasoning,
                              nlohmann::json& assistantMsg,
                              std::vector<nlohmann::json>& historyAdditions) const {
    (void)iterReasoning;   // на будущее (сейчас не используется в формировании assistantMsg)

    // Сообщение ассистента с tool_calls (обязательно для API).
    nlohmann::json tcArray = nlohmann::json::array();
    for (const auto& a : calls) {
        tcArray.push_back({
            {"id",   a.id},
            {"type", "function"},
            {"function", {
                {"name",      a.name},
                {"arguments", a.arguments}
            }}
        });
    }
    assistantMsg = {
        {"role", "assistant"},
        {"content", iterContent.empty() ? nlohmann::json(nullptr) : nlohmann::json(iterContent)},
        {"tool_calls", tcArray}
    };
    historyAdditions.push_back(assistantMsg);

    // Выполняем каждый инструмент последовательно.
    std::vector<std::string> results(calls.size());
    for (std::size_t i = 0; i < calls.size(); ++i) {
        const auto& a = calls[i];
        spdlog::info("[ChatHelper] Tool call: {} ({})", a.name, a.arguments);
        std::string result = execTool(input, a.id, a.name, a.arguments);
        spdlog::info("[ChatHelper] Tool call result: {}", result);
        results[i] = std::move(result);
    }
    for (std::size_t i = 0; i < calls.size(); ++i) {
        historyAdditions.push_back({
            {"role", "tool"},
            {"tool_call_id", calls[i].id},
            {"content", results[i]}
        });
    }
}

// ============================================================================
// MakeFinal — собрать финальный ChatRunResult.
// ============================================================================
ChatRunResult ChatHelper::MakeFinal(const std::string& content, const std::string& reasoning) {
    ChatRunResult r;
    r.isError   = false;
    r.aborted   = false;
    r.content   = content;
    r.reasoning = reasoning;
    return r;
}

// ============================================================================
// Run — весь агентный цикл: setup + стрим-петля с tool calls.
// ============================================================================
ChatRunResult ChatHelper::Run(const Events::ChatMessage& input,
                              const std::vector<StoredMessage>& history) {
    if (!m_cfg.enabled)
        return Echo(input);

    std::string scheme, host, pathPrefix;
    int port = 80;
    if (!ParseBaseUrl(m_cfg.base_url, scheme, host, port, pathPrefix)) {
        ChatRunResult r;
        r.isError = true;
        r.content = "Некорректный llm.base_url";
        return r;
    }

    httplib::Client cli(scheme + "://" + host + ":" + std::to_string(port));
    httplib::Headers headers;
    BuildHttpClient(scheme, host, port, cli, headers);

    std::vector<nlohmann::json> messages;
    nlohmann::json tools_array;
    PrepareRequest(m_cfg.system_prompt, history, input.text, messages, tools_array);

    nlohmann::json body = {
        {"model",       m_cfg.model},
        {"messages",    messages},
        {"temperature", m_cfg.temperature},
        {"max_tokens",  m_cfg.max_tokens},
        {"stream",      true}
    };
    if (!tools_array.empty()) body["tools"] = tools_array;

    std::string finalContent;
    std::string finalReasoning;

    try {
        for (int iter = 0; iter < m_cfg.max_tool_iterations; ++iter) {
            std::string buffer;
            std::string iterContent;
            std::string iterReasoning;
            std::vector<ToolCallAcc> acc;
            bool aborted = false;

            auto emitDelta = [&](const std::string& chunk, Events::DeltaKind kind) {
                if (chunk.empty()) return;
                if (kind == Events::DeltaKind::Content) iterContent += chunk;
                else                                    iterReasoning += chunk;

                Events::ChatDelta d;
                d.clientId = input.clientId;
                d.chatId   = input.chatId;
                d.text     = chunk;
                d.kind     = kind;
                if (m_onDelta) m_onDelta(d, kind);
            };

            auto receiver = [&](const char* data, std::size_t len) -> bool {
                // false ТОЛЬКО при явном stop (Shutdown). Любой другой false
                // заставит httplib прервать запрос с Error::Canceled.
                if (m_stop.stop_requested()) { aborted = true; return false; }
                buffer.append(data, len);
                ConsumeSse(buffer, acc, emitDelta);
                return true;
            };

            httplib::Result res = PostStream(cli, headers,
                                             pathPrefix + "/v1/chat/completions",
                                             body, std::move(receiver));

            std::string errContent;
            if (CheckResponse(res, errContent) == StepStatus::Error) {
                ChatRunResult r;
                r.isError = true;
                r.content = std::move(errContent);
                return r;
            }
            if (aborted) {
                ChatRunResult r;
                r.aborted   = true;
                r.content   = iterContent;
                r.reasoning = iterReasoning;
                return r;
            }

            // ФАЗА A: модель попросила инструменты → выполняем и продолжаем цикл.
            if (!acc.empty()) {
                std::vector<nlohmann::json> additions;
                nlohmann::json assistantMsg;
                ExecuteCalls(input, acc, m_toolExec,
                             iterContent, iterReasoning,
                             assistantMsg, additions);

                messages.push_back(assistantMsg);
                for (auto& m : additions) messages.push_back(std::move(m));

                if (!iterContent.empty())   finalContent   += iterContent;
                if (!iterReasoning.empty()) finalReasoning += iterReasoning;

                // Обновляем тело следующего запроса — история выросла.
                body["messages"] = messages;

                continue;   // ← БЫЛО return r; — цикл обрывался на первом tool_call
            }

            // ФАЗА C: tool_calls нет → финальный ответ.
            finalContent   += iterContent;
            finalReasoning += iterReasoning;
            return MakeFinal(finalContent, finalReasoning);
        }

        ChatRunResult r;
        r.isError = true;
        r.content = "Превышен лимит вызовов инструментов ("
                  + std::to_string(m_cfg.max_tool_iterations) + " итераций)";
        return r;
    } catch (const std::exception& e) {
        spdlog::error("[ChatHelper] Run выбросил исключение: {}", e.what());
        ChatRunResult r;
        r.isError = true;
        r.content = std::string("Ошибка модели/тула: ") + e.what();
        return r;
    }
}

} // namespace SHam::Systems