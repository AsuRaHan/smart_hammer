#include "Systems/LlmClient.h"

#include <httplib.h>
#include <map>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Systems {

LlmClient::LlmClient(const LlmConfig& cfg,
                     std::vector<std::shared_ptr<ITool>>&& tools,
                     McpClient* mcpClient,
                     std::stop_token stop)
    : m_cfg(cfg),
      m_localTools(std::move(tools)),
      m_mcp(mcpClient),
      m_stop(std::move(stop)) {

    // Объединённая схема: локальные (приоритет) → MCP.
    for (const auto& t : m_localTools) {
        m_specs.push_back({t->getName(), t->getDescription(), t->getParameters()});
    }
    if (m_mcp) {
        for (const auto& t : m_mcp->GetTools())
            m_specs.push_back({t.name, t.description, t.input_schema});
    }
}

void LlmClient::SetHandlers(DeltaHandler      delta,
                            ToolCallHandler   toolCall,
                            ToolResultHandler toolResult)
{
    m_onDelta      = std::move(delta);
    m_onToolCall   = std::move(toolCall);
    m_onToolResult = std::move(toolResult);
}

// --- Разбор base_url на scheme / host / port / pathPrefix. ---
bool LlmClient::ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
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

// --- Выполнение инструмента: эмитит tool_call/tool_result, локальный (приоритет) → MCP. ---
std::string LlmClient::ExecuteToolCall(const Events::ChatMessage& ev, const std::string& callId,
                                       const std::string& name, const std::string& arguments) {
    const std::string resolvedCallId = callId.empty() ? name : callId;

    // UI: модель выбрала инструмент.
    Events::ChatToolCall evCall;
    evCall.clientId  = ev.clientId;
    evCall.chatId    = ev.chatId;
    evCall.callId    = resolvedCallId;
    evCall.name      = name;
    evCall.arguments = arguments;
    if (m_onToolCall) m_onToolCall(evCall);

    // Выбор реализации: локальный (приоритет) → MCP.
    std::string result;
    if (HasLocalTool(name)) {
        nlohmann::json argsJson;
        try { argsJson = nlohmann::json::parse(arguments); }
        catch (...) { argsJson = nlohmann::json::object(); }
        result = ExecuteRawTool(name, argsJson);
    } else if (m_mcp) {
        nlohmann::json argsJson;
        try { argsJson = nlohmann::json::parse(arguments); }
        catch (...) { argsJson = nlohmann::json::object(); }
        result = m_mcp->CallTool(name, argsJson);
    } else {
        result = "Error: tool '" + name + "' not found (no local tool, no MCP)";
    }

    // UI: результат инструмента.
    Events::ChatToolResult evRes;
    evRes.clientId = ev.clientId;
    evRes.chatId   = ev.chatId;
    evRes.callId   = resolvedCallId;
    evRes.name     = name;
    evRes.result   = result;
    if (m_onToolResult) m_onToolResult(evRes);

    return result;
}

// --- Есть ли локальный тул с таким именем. ---
bool LlmClient::HasLocalTool(const std::string& name) const {
    for (const auto& t : m_localTools)
        if (t->getName() == name) return true;
    return false;
}

// --- Чистое исполнение инструмента (без UI). ---
std::string LlmClient::ExecuteRawTool(const std::string& name, const nlohmann::json& args) {
    for (const auto& t : m_localTools) {
        if (t->getName() == name) return t->execute(args);
    }
    return "Error: unknown tool '" + name + "'";
}

// --- Обработка одного блока сырых байт SSE: строки data:, JSON-чанки, аккумуляторы tool_calls. ---
void LlmClient::ConsumeSse(std::string& buffer, SseAccumulator& acc,
                           const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta,
                           bool& done) {
    done = false;
    std::size_t pos;
    while ((pos = buffer.find('\n')) != std::string::npos) {
        std::string line = buffer.substr(0, pos);
        buffer.erase(0, pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line.rfind("data:", 0) != 0) continue;

        std::string payload = line.substr(5);
        if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);

        // --- Сырой чанк от модели целиком (уровень trace) ---
        spdlog::trace("[LlmClient] SSE data: {} (size={})", payload, payload.size());

        if (payload == "[DONE]") { done = true; return; }

        try {
            auto j = nlohmann::json::parse(payload);
            if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty()) continue;

            const auto& delta = j["choices"][0].value("delta", nlohmann::json::object());
            if (!delta.is_object()) continue;

            if (delta.contains("content") && delta["content"].is_string()) {
                spdlog::trace("[LlmClient] SSE content: {}", delta["content"].get<std::string>());
                emitDelta(delta["content"].get<std::string>(), Events::DeltaKind::Content);
            } else if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string()) {
                spdlog::trace("[LlmClient] SSE reasoning_content: {}", delta["reasoning_content"].get<std::string>());
                emitDelta(delta["reasoning_content"].get<std::string>(), Events::DeltaKind::Reasoning);
            } else if (delta.contains("reasoning") && delta["reasoning"].is_string()) {
                spdlog::trace("[LlmClient] SSE reasoning: {}", delta["reasoning"].get<std::string>());
                emitDelta(delta["reasoning"].get<std::string>(), Events::DeltaKind::Reasoning);
            }

            if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                for (const auto& tc : delta["tool_calls"]) {
                    const int idx = tc.value("index", 0);
                    auto& a = acc.toolCalls[idx];
                    // Что модель прописала в этом слоте вызова (особенно arguments).
                    spdlog::trace("[LlmClient] tool_call#{} id='{}' name='{}' arguments_raw='{}'",
                                  idx, tc.value("id", ""),
                                  tc.contains("function") && tc["function"].contains("name") ? tc["function"]["name"].dump() : "",
                                  tc.contains("function") && tc["function"].contains("arguments") ? tc["function"]["arguments"].dump() : "");
                    if (tc.contains("id") && tc["id"].is_string()) a.id = tc["id"].get<std::string>();
                    if (tc.contains("function") && tc["function"].is_object()) {
                        const auto& fn = tc["function"];
                        spdlog::trace("[LlmClient] tool_call#{} fn.name='{}' fn.arguments='{}'",
                                      idx, fn.value("name", ""), fn.value("arguments", ""));
                        if (fn.contains("name") && fn["name"].is_string())
                            a.name = fn["name"].get<std::string>();
                        if (fn.contains("arguments") && fn["arguments"].is_string()) {
                            a.arguments += fn["arguments"].get<std::string>();
                            spdlog::trace("[LlmClient] tool_call#{} -> a.arguments now='{}'", idx, a.arguments);
                        }
                    }
                }
            }
        } catch (const std::exception& e) {
            spdlog::debug("[LlmClient] SSE parse skip: {} | '{}'", e.what(), payload.substr(0, 200));
        }
    }
}

// --- Весь цикл модели: setup + стрим-петля с tool calls. ---
LlmClient::ThinkResult LlmClient::Chat(const Events::ChatMessage& input,
                                       const std::vector<StoredMessage>& history) {
    ThinkResult out;

    if (!m_cfg.enabled) {
        out.content = "Эхо от SHam: " + input.text;
        return out;
    }

    std::string scheme, host, pathPrefix;
    int port = 80;
    if (!ParseBaseUrl(m_cfg.base_url, scheme, host, port, pathPrefix)) {
        out.isError = true;
        out.content = "Некорректный llm.base_url";
        return out;
    }

    httplib::Client cli(scheme + "://" + host + ":" + std::to_string(port));
    cli.set_connection_timeout(10, 0);
    cli.set_read_timeout(m_cfg.timeout_sec, 0);
    cli.set_write_timeout(30, 0);

    httplib::Headers headers;
    headers.emplace("Accept", "text/event-stream");
    if (!m_cfg.api_key.empty())
        headers.emplace("Authorization", "Bearer " + m_cfg.api_key);

    // --- История ---
    nlohmann::json messages = nlohmann::json::array();
    if (!m_cfg.system_prompt.empty())
        messages.push_back({{"role", "system"}, {"content", m_cfg.system_prompt}});

    for (const auto& m : history) {
        if (m.role != "user" && m.role != "assistant" && m.role != "system") continue;
        messages.push_back({{"role", m.role}, {"content", m.content}});
    }
    if (messages.empty() ||
        (messages.size() == 1 && messages[0].value("role", "") == "system"))
        messages.push_back({{"role", "user"}, {"content", input.text}});

    // --- Инструменты: локальные (приоритет) + MCP ---
    nlohmann::json tools_array = nlohmann::json::array();
    for (const auto& def : m_specs) {
        tools_array.push_back({
            {"type", "function"},
            {"function", {
                {"name",        def.name},
                {"description", def.description},
                {"parameters",  def.parameters}
            }}
        });
    }

    std::string finalContent;
    std::string finalReasoning;

    try {
        for (int iter = 0; iter < m_cfg.max_tool_iterations; ++iter) {
            std::string buffer;
            std::string iterContent;
            std::string iterReasoning;
            SseAccumulator acc;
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
                if (m_onDelta) m_onDelta(d);
            };

            auto receiver = [&](const char* data, std::size_t len) -> bool {
                // return false ONLY on an explicit stop (Shutdown). Any other false
                // would make httplib bail out with Error::Canceled mid-stream.
                if (m_stop.stop_requested()) { aborted = true; return false; }
                buffer.append(data, len);
                bool done = false;
                // buffer передаём по rvalue-ссылке, но move НЕ делаем: объект
                // переиспользуется между чанками, а ConsumeSse редактирует его на месте.
                ConsumeSse(buffer, acc, emitDelta, done);
                // NOTE: always keep reading here. In cpp-httplib a ContentReceiver
                // returning false means "abort the request", which the library turns
                // into error = Canceled ("Connection handling canceled"). Old code
                // returned `done`, which is true only on a [DONE] marker; OpenAI-style
                // and most local LLMs (e.g. 'ani' on 8080) send no [DONE] and just
                // close the connection -> the receiver returned false on the FIRST
                // content chunk and the agent never answered. `done` is still computed
                // by ConsumeSse; we simply no longer tie the return value to it.
                return true;
            };

            nlohmann::json body = {
                {"model", m_cfg.model},
                {"messages", messages},
                {"temperature", m_cfg.temperature},
                {"max_tokens", m_cfg.max_tokens},
                {"stream", true}          // <-- стриминг
            };
            if (!tools_array.empty()) body["tools"] = tools_array;

            // --- Полный телесный JSON запроса (уровень trace) для отладки модели ---
            //spdlog::trace("[LlmClient] Iter {} REQUEST body(size={}B): {}",
            //              iter, body.dump().size(), body.dump());
            //spdlog::trace("[LlmClient] Iter {} POST {} stream=true tools={} ->",
            //              iter, pathPrefix + "/v1/chat/completions", tools_array.size());

            auto res = cli.Post(pathPrefix + "/v1/chat/completions", headers, body.dump(),
                                 "application/json", receiver);
            if (!res) {
                out.isError = true;
                out.content = std::string("Ошибка связи с моделью: ") + httplib::to_string(res.error());
                return out;
            }
            if (res->status != 200) {
                out.isError = true;
                out.content = "Модель вернула HTTP " + std::to_string(res->status)
                             + ": " + res->body.substr(0, 300);
                return out;
            }
            if (aborted) {
                out.content = iterContent;
                out.reasoning = iterReasoning;
                return out;
            }

            // Есть tool calls?
            if (!acc.toolCalls.empty()) {
                // Сообщение ассистента с tool_calls (обязательно для API).
                nlohmann::json tcArray = nlohmann::json::array();
                for (auto& [idx, a] : acc.toolCalls) {
                    tcArray.push_back({
                        {"id",   a.id},
                        {"type", "function"},
                        {"function", {
                            {"name",      a.name},
                            {"arguments", a.arguments}
                        }}
                    });
                }
                nlohmann::json assistantMsg = {
                    {"role", "assistant"},
                    {"content", iterContent.empty() ? nullptr : nlohmann::json(iterContent)},
                    {"tool_calls", tcArray}
                };
                messages.push_back(assistantMsg);

                // Выполняем каждый инструмент.
                for (auto& [idx, a] : acc.toolCalls) {
                    spdlog::info("[LlmClient] Tool call: {} ({})", a.name, a.arguments);
                    std::string result = ExecuteToolCall(input, a.id, a.name, a.arguments);
                    spdlog::info("[LlmClient] Tool call result: {}", result);
                    messages.push_back({
                        {"role", "tool"},
                        {"tool_call_id", a.id},
                        {"content", result}
                    });
                }

                if (!iterContent.empty())   finalContent   += iterContent;
                if (!iterReasoning.empty()) finalReasoning += iterReasoning;

                continue;   // крутим цикл
            }

            // Нет tool calls — это финальный ответ.
            finalContent   += iterContent;
            finalReasoning += iterReasoning;
            out.content    = finalContent;
            out.reasoning  = finalReasoning;
            return out;
        }
        out.isError = true;
        out.content = "Превышен лимит вызовов инструментов (10 итераций)";
    } catch (const std::exception& e) {
        spdlog::error("[LlmClient] Chat выбросил исключение: {}", e.what());
        // Не убит весь сервер из-за одного чанка/тула: сбрасываем в isError —
        // AgentSystem сам эмитит ChatResponse(error) клиенту.
        out.isError = true;
        out.content = std::string("Ошибка модели/тула: ") + e.what();
        out.reasoning.clear();
        return out;
    }
    return out;
}

} // namespace SHam::Systems
