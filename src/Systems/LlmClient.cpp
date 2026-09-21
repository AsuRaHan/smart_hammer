#include "Systems/LlmClient.h"
#include <httplib.h>
#include <algorithm>
#include <map>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Systems {

namespace {
// Жёсткий верхний предел итераций — страховка от зацикливания, даже если
// конфиг выставит что-то абсурдное. Применяется как min(cfg, cap).
constexpr int kMaxIterationsHardCap = 1000;

// Формирует поле "content" сообщения:
//   без картинок — plain строка;
//   с картинками — массив OpenAI-совместимого формата:
//   [{"type":"text","text"}, {"type":"image_url","image_url":{"url":data-URL}}, ...].
// urls — готовые data-URL (из input.images или прочитанные из истории).
nlohmann::json BuildContent(const std::string& text, const std::vector<std::string>& urls)
{
    if (urls.empty()) return text;
    nlohmann::json arr = nlohmann::json::array();
    if (!text.empty()) arr.push_back({"type", "text", "text", text});
    for (const auto& url : urls)
        arr.push_back({"type", "image_url", "image_url", {"url", url}});
    return arr;
}
} // namespace

LlmClient::LlmClient(const LlmConfig& cfg,
                     std::vector<std::shared_ptr<ITool>>&& tools,
                     McpClient* mcpClient,
                     std::stop_token stop)
    : m_cfg(cfg),
      m_localTools(std::move(tools)),
      m_mcp(mcpClient),
      m_stop(stop) {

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

// --- Один проход по m_localTools: указатель или nullptr. ---
ITool* LlmClient::FindLocalTool(const std::string& name) const {
    for (const auto& t : m_localTools)
        if (t->getName() == name) return t.get();
    return nullptr;
}

// --- Чистое исполнение инструмента (без UI). ---
std::string LlmClient::ExecuteRawTool(ITool& tool, const nlohmann::json& args) {
    return tool.execute(args);
}

// --- Выполнение инструмента: эмитит tool_call/tool_result, локальный (приоритет) → MCP.
// step — выходной параметр: сюда кладётся [{callId, name, arguments, result}] для сохранения в историю.
std::string LlmClient::ExecuteToolCall(const Events::ChatMessage& ev, const std::string& callId,
                                       const std::string& name, const std::string& arguments,
                                       StoredToolStep& step) {
    const std::string resolvedCallId = callId.empty() ? name : callId;

    // --- Отладка: почему a.arguments пустой? ---
    spdlog::debug("[LlmClient] ExecuteToolCall name='{}' id='{}' argsEmpty={} argsLen={} first32='{}'",
                  name, resolvedCallId,
                  arguments.empty(), arguments.size(),
                  arguments.size() <= 320 ? arguments : (arguments.substr(0, 320) + "..."));

    // UI: модель выбрала инструмент.
    Events::ChatToolCall evCall;
    evCall.clientId  = ev.clientId;
    evCall.chatId    = ev.chatId;
    evCall.callId    = resolvedCallId;
    evCall.name      = name;
    evCall.arguments = arguments;
    if (m_onToolCall) m_onToolCall(evCall);

    // Разбор аргументов один раз — используется и локальным, и MCP-путём.
    nlohmann::json argsJson;
    try { argsJson = nlohmann::json::parse(arguments); }
    catch (...) { argsJson = nlohmann::json::object(); }

    // Выбор реализации: локальный (приоритет) → MCP.
    std::string result;
    if (ITool* local = FindLocalTool(name)) {
        result = ExecuteRawTool(*local, argsJson);
    } else if (m_mcp) {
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

    // Истории чата: кладём шаг инструмента (callId/name/arguments/result).
    step.callId       = resolvedCallId;
    step.name         = name;
    step.arguments    = arguments;
    step.result       = result;

    return result;
}

// --- Обработка одного блока сырых байт SSE: строки data:, JSON-чанки, аккумуляторы tool_calls. ---
void LlmClient::ConsumeSse(std::string& buffer, SseAccumulator& acc,
                           const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta) {
    std::size_t pos;
    while ((pos = buffer.find('\n')) != std::string::npos) {
        std::string line = buffer.substr(0, pos);
        buffer.erase(0, pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line.rfind("data:", 0) != 0) continue;

        std::string payload = line.substr(5);
        if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);

        // [DONE] — просто пропускаем: соединение всё равно закроется сервером,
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
                    auto& a = acc.toolCalls[idx];
                    //spdlog::trace("[LlmClient] tool_call#{} id='{}' name='{}' arguments_raw='{}'",
                    //              idx, tc.value("id", ""),
                    //              tc.contains("function") && tc["function"].contains("name") ? tc["function"]["name"].dump() : "",
                    //              tc.contains("function") && tc["function"].contains("arguments") ? tc["function"]["arguments"].dump() : "");
                    if (tc.contains("id") && tc["id"].is_string()) a.id = tc["id"].get<std::string>();
                    if (tc.contains("function") && tc["function"].is_object()) {
                        const auto& fn = tc["function"];
                        // spdlog::trace("[LlmClient] tool_call#{} fn.name='{}' fn.arguments='{}'",
                        //               idx, fn.value("name", ""), fn.value("arguments", ""));
                        if (fn.contains("name") && fn["name"].is_string())
                            a.name = fn["name"].get<std::string>();

                        // --- Аргументы: складываем по чанкам, независимо от типа.
                        // OpenAI присылает arguments как JSON-строку; некоторые
                        // серверы — как объект/массив. Нормализуем всё к строке.
                        if (fn.contains("arguments")) {
                            const auto& argVal = fn["arguments"];
                            if (argVal.is_string()) {
                                a.arguments += argVal.get<std::string>();
                            } else if (argVal.is_object() || argVal.is_array()) {
                                a.arguments += argVal.dump();
                            }
                            // number/bool/null -> ничего не добавляем.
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

        // Картинки этого тёрна (из истории) -> data-URL. Без vision картинки
        // модель просто проигнорирует/вернёт 400, поэтому ставим safety-флажок.
        std::vector<std::string> urls;
        for (const auto& p : m.attachments) {
            std::string url;
            if (m_store) url = m_store->DataUrlForPath(p);
            if (url.empty()) continue;
            if (!m_cfg.vision) {
                spdlog::warn("[LlmClient] text-model '{}' got image '{}' — llm.vision off, ignoring",
                             m_cfg.model, p);
                continue;
            }
            urls.push_back(url);
        }
        messages.push_back({{"role", m.role}, {"content", BuildContent(m.content, urls)}});
    }
    // Аварийный путь: если history не содержит user-turn (см. контракт Chat),
    // подставляем текущий текст. В обычном потоке history уже содержит его.
    if (messages.empty() ||
        (messages.size() == 1 && messages[0].value("role", "") == "system")) {
        std::vector<std::string> urls;
        if (!input.images.empty()) {
            if (!m_cfg.vision) {
                spdlog::warn("[LlmClient] text-model '{}' got images — llm.vision off, ignoring", m_cfg.model);
            } else {
                urls = input.images;   // уже data-URL из UI
            }
        }
        messages.push_back({{"role", "user"}, {"content", BuildContent(input.text, urls)}});
    }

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
    std::vector<StoredToolStep> collected;   // шаги инструментов для сохранения в историю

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
                ConsumeSse(buffer, acc, emitDelta);
                // NOTE: always keep reading here. In cpp-httplib a ContentReceiver
                // returning false means "abort the request", which the library turns
                // into error = Canceled. OpenAI-style and most local LLMs send no
                // [DONE] and just close the connection; returning false on a content
                // chunk kills the agent response before it starts.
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
                out.content   = iterContent;
                out.reasoning = iterReasoning;
                out.tools     = std::move(collected);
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

                // --- Отладка: финальные склеенные вызовы до выполнения (чем дошли аргументы) ---
                // for (auto& [idx, a] : acc.toolCalls) {
                //     spdlog::info("[LlmClient] [DEBUG] tool_call name='{}' id='{}' args='{}' args_len={}",
                //                  a.name, a.id, a.arguments, a.arguments.size());
                // }

                // Выполняем каждый инструмент.
                // collected заранее резервируем под один StoredToolStep на каждый tool-call:
                // ExecuteToolCall заполняет этот шаг (callId/name/arguments/result), и мы
                // сохраняем его в историю чата. Раньше collected не создавался, поэтому
                // collected[idx] падал с "vector subscript out of range".
                collected.resize(acc.toolCalls.size());
                for (auto& [idx, a] : acc.toolCalls) {
                    // spdlog::info("[LlmClient] Tool call: {} ({})", a.name, a.arguments);
                    std::string result = ExecuteToolCall(input, a.id, a.name, a.arguments, collected[idx]);
                    // spdlog::info("[LlmClient] Tool call result: {}", result);
                    messages.push_back({
                        {"role", "tool"},
                        {"tool_call_id", a.id},
                        {"content", result}
                    });
                    // Сохраняем шаг инструмента в историю чата (если хранилище задано).
                    if (m_store) m_store->AppendToolStep(input.chatId, collected[idx]);
                }

                if (!iterContent.empty())   finalContent   += iterContent;
                if (!iterReasoning.empty()) finalReasoning += iterReasoning;

                continue;   // крутим цикл
            }

            // Нет tool calls — это финальный ответ.
            finalContent   += iterContent;
            finalReasoning += iterReasoning;
            out.content     = finalContent;
            out.reasoning   = finalReasoning;
            out.tools       = std::move(collected);
            return out;
        }
        out.isError = true;
        out.content = "Превышен лимит вызовов инструментов ("
                    + std::to_string(m_cfg.max_tool_iterations) + " итераций)";
    } catch (const std::exception& e) {
        spdlog::error("[LlmClient] Chat выбросил исключение: {}", e.what());
        out.isError = true;
        out.content = std::string("Ошибка модели/тула: ") + e.what();
        out.reasoning.clear();
        return out;
    }
    return out;
}

} // namespace SHam::Systems