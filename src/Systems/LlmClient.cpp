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
    if (!text.empty()) arr.push_back({{"type", "text"}, {"text", text}});
    for (const auto& url : urls) {
        nlohmann::json imageUrl = nlohmann::json::object();
        imageUrl["url"] = url;

        nlohmann::json part = nlohmann::json::object();
        part["type"]      = "image_url";
        part["image_url"] = imageUrl;

        arr.push_back(part);
    }
    return arr;
}

// Читает data-URL из относительных путей (картинки из истории) через хранилище.
// vision=false — картинки игнорируются (текстовая модель).
std::vector<std::string> LoadUrlsFromPaths(const std::vector<std::string>& paths,
                                               ChatStore* store, const std::string& model,
                                               bool vision)
{
    std::vector<std::string> urls;
    for (const auto& p : paths) {
        std::string url;
        if (store) url = store->DataUrlForPath(p);
        if (url.empty()) continue;
        if (!vision) {
            spdlog::warn("[LlmClient] text-model '{}' got image '{}' — llm.vision off, ignoring",
                         model, p);
            continue;
        }
        urls.push_back(url);
    }
    return urls;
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
std::string LlmClient::ExecuteRawTool(ITool& tool, const nlohmann::json& args)
{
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

    spdlog::debug("[LlmClient] tool_call done name='{}' id='{}' result={} bytes first32='{}'",
                  name, resolvedCallId, result.size(),
                  result.size() <= 320 ? result : (result.substr(0, 320) + "..."));

    return result;
}

// --- Лог одного сырого SSE-чанка, пришедшего от модели (без парсинга). ---
static void LogSseRaw(const std::string& payload)
{
    spdlog::trace("[LlmClient] SSE raw payload={} bytes first128='{}'",
                  payload.size(),
                  payload.size() <= 128 ? payload : (payload.substr(0, 128) + "..."));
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

        // LogSseRaw(payload);

        try {
            auto j = nlohmann::json::parse(payload);
            if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty()) continue;

            const auto& delta = j["choices"][0].value("delta", nlohmann::json::object());
            if (!delta.is_object()) continue;

            // --- Логируем, какие поля пришли в этом чанке (чтобы видеть, чего нет). ---
            // std::string hasContent = delta.contains("content") ? "yes" : "no";
            // std::string hasReasoning = delta.contains("reasoning_content") ? "yes" : "no";
            // std::string hasReasoningAlt = delta.contains("reasoning") ? "yes" : "no";
            // std::string hasToolCalls = delta.contains("tool_calls") ? "yes" : "no";
            // spdlog::debug("[LlmClient] SSE delta fields: content={} reasoning={} reasoning_alt={} tool_calls={} raw='{}'",
            //               hasContent, hasReasoning, hasReasoningAlt, hasToolCalls,
            //               payload.size() <= 300 ? payload : (payload.substr(0, 300) + "..."));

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
                    if (tc.contains("id") && tc["id"].is_string()) a.id = tc["id"].get<std::string>();
                    if (tc.contains("function") && tc["function"].is_object()) {
                        const auto& fn = tc["function"];
                        if (fn.contains("name") && fn["name"].is_string()) {
                            // spdlog::debug("[LlmClient] SSE tool_call#{} name='{}' id='{}'",
                            //               idx, fn["name"].get<std::string>(),
                            //               a.id.empty() ? "(none yet)" : a.id);
                            a.name = fn["name"].get<std::string>();
                        }
                        // --- Аргументы: складываем по чанкам, независимо от типа. ---
                        // OpenAI присылает arguments как JSON-строку; некоторые
                        // серверы — как объект/массив. Нормализуем всё к строке.
                        if (fn.contains("arguments")) {
                            const auto& argVal = fn["arguments"];
                            if (argVal.is_string()) {
                                a.arguments += argVal.get<std::string>();
                            } else if (argVal.is_object() || argVal.is_array()) {
                                a.arguments += argVal.dump();
                            }
                            // spdlog::debug("[LlmClient] SSE tool_call#{} args_len={} accumulated={} first64='{}'",
                            //               idx, argVal.dump().size(), a.arguments.size(),
                            //               a.arguments.size() <= 128 ? a.arguments : (a.arguments.substr(0, 128) + "..."));
                        }
                    }
                }
            }
        } catch (const std::exception& e) {
            spdlog::warn("[LlmClient] SSE parse error: {} | payload='{}'", e.what(), payload.substr(0, 200));
        }
    }
}

// --- Весь цикл модели: setup + стрим-петля с tool calls. ---
LlmClient::ThinkResult LlmClient::Chat(const Events::ChatMessage& input,
                                       const std::vector<StoredMessage>& history) {
    spdlog::info("[LlmClient] Chat start chatId='{}' clientId='{}' text_len={} images={} history={} model='{}'",
                 input.chatId, input.clientId, input.text.size(), input.images.size(),
                 history.size(), m_cfg.model);

    ThinkResult out;

    if (!m_cfg.enabled) {
        out.content = "Эхо от SHam: " + input.text;
        return out;
    }

    std::string scheme, host, pathPrefix;
    int port = 80;
    if (!ParseBaseUrl(m_cfg.base_url, scheme, host, port, pathPrefix)) {
        spdlog::error("[LlmClient] bad base_url '{}' — {}", m_cfg.base_url, "not parseable");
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

        // Картинки этого тёрна -> data-URL.
        // Текущий посыл (только что из UI, input.images) идёт сразу в модель, без
        // посредника через диск — как в старом проекте. Предыдущие тёрны (из истории)
        // читаются по пути из хранилища.
        std::vector<std::string> urls;
        bool isCurrentTurn = (m.role == "user") && (m == history.back());
        if (isCurrentTurn && !input.images.empty()) {
            if (!m_cfg.vision) {
                spdlog::warn("[LlmClient] text-model '{}' got images — llm.vision off, ignoring", m_cfg.model);
            } else {
                urls = input.images;  // уже data-URL из UI
            }
        } else {
            urls = LoadUrlsFromPaths(m.attachments, m_store, m_cfg.model, m_cfg.vision);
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
    m_abort = false;

    try {
        for (int iter = 0; iter < m_cfg.max_tool_iterations; ++iter) {
            if (iter > 0)
                spdlog::warn("[LlmClient] iteration {} of {} started", iter, m_cfg.max_tool_iterations);

            // --- Проверка прерывания по atomic-флагу (кнопка "Стоп" в UI). ---
            // Устанавливается AgentSystem при обработке ChatStop. Проверяем до каждого шага цикла:
            // оборвём ожидание ответа инструмента, прежде чем запускать следующий POST к модели.
            if (m_abort) {
                spdlog::info("[LlmClient] aborted before iteration {} by user request", iter);
                out.isError = true;
                out.content   = std::string("Операция прервана пользователем на шаге ") + std::to_string(iter);
                out.reasoning.clear();
                return out;
            }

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
                if (m_abort) {
                    spdlog::info("[LlmClient] aborted before iteration {} by user request", iter);
                    return;
                }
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
                if (m_abort) {
                    spdlog::info("[LlmClient] aborted before iteration {} by user request", iter);
                    return false;
                }
                return true;
            };

            // --- Лог запроса: модель, кол-во сообщений, размер картинки (без base64). ---
            nlohmann::json body = {
                {"model", m_cfg.model},
                {"messages", messages},
                {"temperature", m_cfg.temperature},
                {"max_tokens", m_cfg.max_tokens},
                {"stream", true}          // <-- стриминг
            };
            if (!tools_array.empty()) body["tools"] = tools_array;

            // --- ЛОГИРУЕМ ТЕЛО ЗАПРОВА, КОТОРОЕ ОТПРАВЛЯЕМ В МОДЕЛЬ. ---
            // Показываем структуру с картинками (data-URLы обрезаем, чтобы не раздувать лог),
            // а также итоговый размер тела в байтах. Это нужно, чтобы видеть, что мы шлём
            // (и почему сервер модели может вернуть 500 при картинке).
            const std::string body_str = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

            auto res = cli.Post(pathPrefix + "/v1/chat/completions", headers, body_str,
                                 "application/json", receiver);
            if (!res) {
                spdlog::error("[LlmClient] POST failed: {}", httplib::to_string(res.error()));
                out.isError = true;
                out.content = std::string("Ошибка связи с моделью: ") + httplib::to_string(res.error());
                return out;
            }
            if (res->status != 200) {
                // --- УЛУЧШЕННАЯ ДИАГНОСТИКА ОШИБКИ LLM (как в старом проекте) ---
                spdlog::error("[LlmClient] POST HTTP {} (body={}B) —{}",
                              res->status,
                              static_cast<long>(body_str.size()),
                              res->body.empty() ? " тело пустое" : res->body.substr(0, 500));
                spdlog::error("[LlmClient] === Тело ЗАПРОСА, которое мы отправили ===");
                spdlog::error("[LlmClient] {}", body_str);
                spdlog::error("[LlmClient] === Тело ОТВЕТА модели (HTTP {}) ===", res->status);
                spdlog::error("[LlmClient] {}", res->body);
                out.isError = true;
                out.content = "Модель вернула HTTP " + std::to_string(res->status)
                              + ": " + (res->body.empty() ? "" : res->body.substr(0, 300));
                return out;
            }
            if (aborted) {
                spdlog::info("[LlmClient] aborted before final answer; content={} bytes", iterContent.size());
                out.content   = iterContent;
                out.reasoning = iterReasoning;
                out.tools     = std::move(collected);
                return out;
            }

            // Есть tool calls?
            if (!acc.toolCalls.empty()) {
                spdlog::info("[LlmClient] parsed {} tool_call(s):", acc.toolCalls.size());
                for (auto& [idx, a] : acc.toolCalls) {
                    spdlog::info("[LlmClient]   tc#{} name='{}' id='{}' args_len={} first128='{}'",
                                 idx, a.name, a.id, a.arguments.size(),
                                 a.arguments.size() <= 128 ? a.arguments : (a.arguments.substr(0, 128) + "..."));
                }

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
                // collected заранее резервируем под один StoredToolStep на каждый tool-call:
                // ExecuteToolCall заполняет этот шаг (callId/name/arguments/result), и мы
                // сохраняем его в историю чата. Раньше collected не создавался, поэтому
                // collected[idx] падал с "vector subscript out of range".
                collected.resize(acc.toolCalls.size());
                for (auto& [idx, a] : acc.toolCalls) {
                    if (aborted) {
                        spdlog::info("[LlmClient] toolCalls aborted before final answer; content={} bytes", iterContent.size());
                        out.content   = iterContent;
                        out.reasoning = iterReasoning;
                        out.tools     = std::move(collected);
                        return out;
                    }
                    spdlog::info("[LlmClient] executing tool '{}' (id='{}')", a.name, a.id);
                    std::string result = ExecuteToolCall(input, a.id, a.name, a.arguments, collected[idx]);
                    spdlog::info("[LlmClient] tool '{}' result={} bytes", a.name, result.size());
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
            spdlog::info("[LlmClient] final answer; content={} bytes reasoning={} bytes",
                         iterContent.size(), iterReasoning.size());
            finalContent   += iterContent;
            finalReasoning += iterReasoning;
            out.content     = finalContent;
            out.reasoning   = finalReasoning;
            out.tools       = std::move(collected);
            return out;
        }
        spdlog::warn("[LlmClient] exceeded {} tool iterations", m_cfg.max_tool_iterations);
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
