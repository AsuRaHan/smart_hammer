#include "Systems/LlmClient.h"

#include <httplib.h>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <fstream>

namespace SHam::Systems {

namespace {

constexpr std::size_t kPreviewLen = 320;

std::string Preview(const std::string& s, std::size_t n = kPreviewLen) {
    return s.size() <= n ? s : s.substr(0, n) + "...";
}

// content сообщения:
//   без картинок — строка;
//   с картинками — OpenAI-совместимый multimodal-массив.
nlohmann::json BuildContent(const std::string& text, const std::vector<std::string>& urls)
{
    if (urls.empty()) return text;

    nlohmann::json arr = nlohmann::json::array();
    if (!text.empty()) arr.push_back({{"type", "text"}, {"text", text}});
    for (const auto& url : urls) {
        arr.push_back({
            {"type", "image_url"},
            {"image_url", {{"url", url}}}
        });
    }
    return arr;
}

} // namespace

// ---------------------------------------------------------------------------
// Ctor / handlers
// ---------------------------------------------------------------------------

LlmClient::LlmClient(const LlmConfig& cfg,
                     std::vector<std::shared_ptr<ITool>>&& tools,
                     std::vector<std::unique_ptr<McpClient>> mcpClients,
                     std::stop_token stop)
    : m_cfg(cfg),
      m_localTools(std::move(tools)),
      m_mcp(std::move(mcpClients)),
      m_stop(stop)
{
    // ContextMeter — счётчик заполнения окна модели (Usage widget).
    // n_ctx берётся из конфига; если не задан — дефолт 262144 (как в конфиге).
    // /v1/tokenize на том же base_url, что и чат-запросы.
    m_contextMeter = ContextMeter(cfg.n_ctx, cfg.model, cfg.base_url, cfg.api_key);
    if (m_contextMeter.GetNCtx() > 0) {
        spdlog::info("[LlmClient] context meter ready model='{}' n_ctx={} safety_margin={} recent_tool_results_full={}",
                     cfg.model, cfg.n_ctx, cfg.safety_margin, cfg.recent_tool_results_full);
    } else {
        spdlog::warn("[LlmClient] context meter n_ctx=0 — Usage widget покажет 0% (нужно llm.n_ctx)");
    }
    for (const auto& t : m_localTools)
        m_specs.push_back({t->getName(), t->getDescription(), t->getParameters()});

    const std::string nsSep = "__";
    for (const auto& client : m_mcp) {
        if (!client) continue;
        const std::string serverId = client->GetServerId();

        for (const auto& t : client->GetTools()) {
            std::string prefixedName = serverId + nsSep + t.name;
            m_specs.push_back({prefixedName, t.description, t.input_schema});
            spdlog::info("[LlmClient] Registered tool '{}' as '{}' (server '{}')",
                        t.name, prefixedName, serverId);
        }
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

// ---------------------------------------------------------------------------
// URL
// ---------------------------------------------------------------------------

bool LlmClient::ParseBaseUrl(const std::string& url, std::string& scheme, std::string& host,
                             int& port, std::string& pathPrefix) const
{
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
        try { port = std::stoi(u.substr(c + 1)); }
        catch (...) { return false; }
    } else {
        host = u;
        port = (scheme == "https") ? 443 : 80;
    }
    return !host.empty();
}

// ---------------------------------------------------------------------------
// ContextMeter (Usage widget)
// ---------------------------------------------------------------------------

ContextUsage LlmClient::GetUsage(const Events::ChatMessage&       input,
                                 const std::vector<StoredMessage>& history) const
{
    // Токены полного промпта (system + история + ввод) через /v1/chat/completions,
    // который точно знает, сколько токенов уходит в модель. UI-виджет рисует полоску.
    const int used = CountPromptTokens(input, history);
    ContextUsage u = m_contextMeter.Snapshot();
    u.used = used;
    u.ok   = used > 0;
    return u;
}

int LlmClient::CountPromptTokens(const Events::ChatMessage&       input,
                                 const std::vector<StoredMessage>& history) const
{
    // llama.cpp НЕ реализовал /v1/tokenize (возвращает 404), поэтому точные токены
    // считаем через /v1/chat/completions с max_tokens=1, stream=false.
    // Ответ содержит usage.prompt_tokens — это ровно столько токенов, сколько
    // модель «увидела» в промпте (system + вся история + текущий ввод).
    //
    // Максимально короткое время: max_tokens=1 → модель генерирует ровно 1 токен
    // и оборачивается length, не тратя время на генерацию ответа.

    std::string scheme, host, pathPrefix;
    int port = 80;
    if (!ParseBaseUrl(m_cfg.base_url, scheme, host, port, pathPrefix)) {
        spdlog::error("[LlmClient] CountPromptTokens: bad base_url '{}' — не распарсен",
                      m_cfg.base_url);
        return 0;
    }

    if (!m_cfg.enabled) return 0;

    httplib::Client cli(scheme + "://" + host + ":" + std::to_string(port));
    cli.set_connection_timeout(10, 0);
    cli.set_read_timeout(m_cfg.timeout_sec, 0);

    httplib::Headers headers;
    headers.emplace("Accept", "application/json");
    if (!m_cfg.api_key.empty())
        headers.emplace("Authorization", "Bearer " + m_cfg.api_key);

    nlohmann::json messages = BuildMessages(input, history);
    nlohmann::json body = {
        {"model",       m_cfg.model},
        {"messages",    messages},
        {"max_tokens",  1},
        {"stream",      false}
    };
    const std::string body_str = body.dump();

    std::string responseBody;
    auto res = cli.Post(pathPrefix + "/v1/chat/completions", headers, body_str,
                        "application/json",
                        [&](const char* data, std::size_t len) -> bool {
                            responseBody.append(data, len);
                            return true;
                        });
    if (!res || res->status != 200) {
        spdlog::warn("[LlmClient] CountPromptTokens: HTTP {} ({}B) — {}",
                     res ? res->status : 0,
                     res && !res->body.empty() ? res->body.size() : 0,
                     res && !res->body.empty()
                         ? Preview(res->body, 300)
                         : "empty body");
        return 0;
    }

    try {
        auto j = nlohmann::json::parse(res->body);
        if (j.contains("usage") && j["usage"].contains("prompt_tokens")) {
            return j["usage"]["prompt_tokens"].get<int>();
        }
        spdlog::warn("[LlmClient] CountPromptTokens: usage.prompt_tokens отсутствует в {}",
                     res->body);
    } catch (const std::exception& e) {
        spdlog::warn("[LlmClient] CountPromptTokens: parse error: {}", e.what());
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Messages / tools
// ---------------------------------------------------------------------------

std::vector<std::string> LlmClient::ResolveImageUrls(const StoredMessage& m,
                                                     const Events::ChatMessage& input,
                                                     bool isCurrentTurn) const
{
    if (isCurrentTurn && !input.images.empty()) {
        if (!m_cfg.vision) {
            spdlog::warn("[LlmClient] text-model '{}' got images — llm.vision off, ignoring",
                         m_cfg.model);
            return {};
        }
        return input.images;
    }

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
        urls.push_back(std::move(url));
    }
    return urls;
}

// эксперементальная!!!!!!!!! не удалять не менять. не напоминать пока не спрошу
nlohmann::json LlmClient::BuildMessages(const Events::ChatMessage&       input,
                                        const std::vector<StoredMessage>& history) const
{
    nlohmann::json messages = nlohmann::json::array();

    if (!m_cfg.system_prompt.empty())
        messages.push_back({{"role", "system"}, {"content", m_cfg.system_prompt}});

    // =========================================================================
    // НАСТРОЙКИ
    // =========================================================================

    // Сколько последних tool-результатов оставить в полном виде.
    // Всё, что старше — сжимается в короткую заглушку.
    const std::size_t kRecentToolResultsFull =
        static_cast<std::size_t>(std::max(0, m_cfg.recent_tool_results_full));

    // Размер заглушки. Модель должна понять, что данные были и что их можно
    // запросить заново, если понадобится.
    constexpr std::size_t kStubMaxChars = 240;

    // Коэффициент для оценки токенов из байтов.
    constexpr double kBytesPerToken = 3.0;

    // Жёсткий кап на итоговое количество сообщений (защита от 200+ сообщений).
    constexpr std::size_t kHardMaxMessages = 80;

    // Максимальный откат при поиске границы user/system.
    constexpr std::size_t kMaxRollback = 20;

    // =========================================================================
    // ШАГ 1: определяем, какие tool-результаты сжимать
    // =========================================================================
    //
    // Идём от конца истории к началу. Первые kRecentToolResultsFull
    // встреченных role=="tool" остаются полными. Всё, что дальше — заглушки.
    //
    // Правило: user и assistant никогда не трогаем. Только содержимое
    // role=="tool" сжимается.

    std::vector<bool> stubTool(history.size(), false);

    {
        std::size_t toolsSeen = 0;
        for (std::size_t i = history.size(); i-- > 0; ) {
            if (history[i].role == "tool") {
                if (toolsSeen >= kRecentToolResultsFull) {
                    stubTool[i] = true;
                }
                ++toolsSeen;
            }
        }
    }

    // =========================================================================
    // ШАГ 2: вычисляем бюджет и определяем startIdx
    // =========================================================================

    const std::size_t ctxSize      = static_cast<std::size_t>(m_cfg.n_ctx);
    const std::size_t maxTokens    = static_cast<std::size_t>(m_cfg.max_tokens > 0
                                                              ? m_cfg.max_tokens : 4096);
    const std::size_t safety       = static_cast<std::size_t>(m_cfg.safety_margin);
    const std::size_t promptBudget = (maxTokens >= ctxSize)
                                    ? (ctxSize > safety ? ctxSize - safety : 1)
                                    : (ctxSize > maxTokens + safety
                                       ? (ctxSize - maxTokens - safety)
                                       : 1);

    // Предупреждение, если max_tokens >= n_ctx (модель не вынесёт столько токенов
    // ответа) — классическая причина потери истории.
    if (maxTokens >= ctxSize) {
        spdlog::warn("[LlmClient] llm.max_tokens ({} <= {}) >= n_ctx ({}). Модель не "
                     "вынесёт столько токенов ответа → бюджет истории = n_ctx - safety. "
                     "Рекомендую понизить max_tokens.",
                     maxTokens, maxTokens, ctxSize);
    }

    // Считаем, сколько уже занято system + tools-схемами.
    std::size_t systemAndTools = 0;
    if (!m_cfg.system_prompt.empty())
        systemAndTools += m_cfg.system_prompt.size() / static_cast<std::size_t>(kBytesPerToken);
    for (const auto& spec : m_specs) {
        systemAndTools += spec.name.size() / static_cast<std::size_t>(kBytesPerToken);
        systemAndTools += spec.description.size() / static_cast<std::size_t>(kBytesPerToken);
        systemAndTools += spec.parameters.dump().size() / static_cast<std::size_t>(kBytesPerToken);
    }

    // Функция оценки размера одного сообщения в токенах.
    auto estimateMsgTokens = [&](const StoredMessage& m, bool stub) -> std::size_t {
        // role=="tool" с включённой заглушкой — фиксированный маленький размер.
        if (m.role == "tool" && stub) {
            return kStubMaxChars / static_cast<std::size_t>(kBytesPerToken) + 32;
        }

        std::size_t bytes = m.content.size() + m.reasoning.size();

        // tool_calls (аргументы) — оставляем всегда, они маленькие.
        if (m.toolCalls.is_array())
            bytes += m.toolCalls.dump().size();

        // Обвязка JSON: role, id, скобки.
        bytes += 64;

        return bytes / static_cast<std::size_t>(kBytesPerToken);
    };

    // Идём с конца, копим токены, пока не упрёмся в бюджет.
    std::size_t accumulated = 0;
    std::size_t startIdx    = history.size();

    while (startIdx > 0) {
        const auto& m = history[startIdx - 1];
        const bool stub = stubTool[startIdx - 1];
        const std::size_t cost = estimateMsgTokens(m, stub);

        // Всегда берём хотя бы одно последнее сообщение (текущий turn).
        if (startIdx < history.size() &&
            systemAndTools + accumulated + cost > promptBudget) {
            break;
        }

        accumulated += cost;
        --startIdx;
    }

    // Откатываемся до границы user/system — не рвать пару assistant(tool_calls)->tool.
    std::size_t rolled = 0;
    while (startIdx > 0 &&
           history[startIdx].role != "user" &&
           history[startIdx].role != "system" &&
           rolled < kMaxRollback)
    {
        --startIdx;
        ++rolled;
    }

    // Жёсткий кап по количеству сообщений.
    if (history.size() - startIdx > kHardMaxMessages) {
        startIdx = history.size() - kHardMaxMessages;
        spdlog::warn("[LlmClient] hard cap applied: {} messages", kHardMaxMessages);
    }

    spdlog::warn("[LlmClient] History: {} -> {} messages, "
                 "est_tokens={} + sys_tools={} vs budget={}, "
                 "tool_stubs={}, startIdx={}, rolled={}",
                 history.size(),
                 history.size() - startIdx,
                 accumulated,
                 systemAndTools,
                 promptBudget,
                 std::count(stubTool.begin() + static_cast<std::ptrdiff_t>(startIdx),
                            stubTool.end(), true),
                 startIdx,
                 rolled);

    // =========================================================================
    // ШАГ 3: сборка сообщений
    // =========================================================================

    for (std::size_t i = startIdx; i < history.size(); ++i) {
        const auto& m = history[i];
        const bool stub = stubTool[i];

        // --- user / system ---
        if (m.role == "user" || m.role == "system") {
            const bool isCurrentTurn = (m.role == "user") && (i + 1 == history.size());

            if (!m.attachments.empty()) {
                if (isCurrentTurn && m_cfg.vision) {
                    std::vector<std::string> urls = ResolveImageUrls(m, input, true);
                    messages.push_back({{"role", m.role},
                                        {"content", BuildContent(m.content, urls)}});
                } else {
                    std::string text = m.content;
                    for (const auto& p : m.attachments) {
                        std::string name = p;
                        if (auto slash = name.find_last_of('/'); slash != std::string::npos)
                            name = name.substr(slash + 1);
                        text += " [image: " + name + "]";
                    }
                    messages.push_back({{"role", m.role}, {"content", text}});
                }
            } else {
                messages.push_back({{"role", m.role}, {"content", m.content}});
            }
            continue;
        }

        // --- assistant ---
        if (m.role == "assistant") {
            nlohmann::json msg = {{"role", "assistant"}};
            msg["content"] = m.content.empty() ? nlohmann::json(nullptr)
                                               : nlohmann::json(m.content);
            if (m.toolCalls.is_array() && !m.toolCalls.empty())
                msg["tool_calls"] = m.toolCalls;
            messages.push_back(std::move(msg));
            continue;
        }

        // --- tool (сжатие старого результата) ---
        if (m.role == "tool") {
            std::string content;
            if (stub) {
                // Заглушка: сообщаем модели, что данные были, но убраны для экономии.
                const std::size_t origSize = m.content.size();
                content = "[tool result removed to save context: "
                        + std::to_string(origSize)
                        + " bytes. Call the tool again if you need this data.]";
            } else {
                content = m.content;
            }
            messages.push_back({
                {"role",         "tool"},
                {"tool_call_id", m.toolCallId},
                {"content",      std::move(content)}
            });
            continue;
        }

        // Прочие роли — пропускаем.
    }

    // Аварийный путь: нет ни одного user.
    const bool hasUserTurn = std::any_of(messages.begin(), messages.end(),
        [](const auto& m) { return m.value("role", "") == "user"; });
    if (!hasUserTurn) {
        std::vector<std::string> urls;
        if (!input.images.empty() && m_cfg.vision) urls = input.images;
        messages.push_back({{"role", "user"}, {"content", BuildContent(input.text, urls)}});
    }

    return messages;
}



// nlohmann::json LlmClient::BuildMessages(const Events::ChatMessage&       input,
//                                         const std::vector<StoredMessage>& history) const
// {
//     nlohmann::json messages = nlohmann::json::array();

//     if (!m_cfg.system_prompt.empty())
//         messages.push_back({{"role", "system"}, {"content", m_cfg.system_prompt}});

//     for (std::size_t i = 0; i < history.size(); ++i) {
//         const auto& m = history[i];

//         if (m.role == "user" || m.role == "system") {
//             const bool isCurrentTurn = (m.role == "user") && (i + 1 == history.size());

//             if (!m.attachments.empty()) {
//                 if (isCurrentTurn && m_cfg.vision) {
//                     std::vector<std::string> urls = ResolveImageUrls(m, input, true);
//                     messages.push_back({{"role", m.role}, {"content", BuildContent(m.content, urls)}});
//                 } else {
//                     std::string text = m.content;
//                     for (const auto& p : m.attachments) {
//                         std::string name = p;
//                         if (auto slash = name.find_last_of('/'); slash != std::string::npos)
//                             name = name.substr(slash + 1);
//                         text += " [image: " + name + "]";
//                     }
//                     messages.push_back({{"role", m.role}, {"content", text}});
//                 }
//             } else {
//                 messages.push_back({{"role", m.role}, {"content", m.content}});
//             }
//             continue;
//         }

//         if (m.role == "assistant") {
//             nlohmann::json msg = {{"role", "assistant"}};
//             msg["content"] = m.content.empty() ? nlohmann::json(nullptr)
//                                                : nlohmann::json(m.content);
//             if (m.toolCalls.is_array() && !m.toolCalls.empty())
//                 msg["tool_calls"] = m.toolCalls;
//             messages.push_back(std::move(msg));
//             continue;
//         }

//         if (m.role == "tool") {
//             messages.push_back({
//                 {"role",         "tool"},
//                 {"tool_call_id", m.toolCallId},
//                 {"content",      m.content}
//             });
//             continue;
//         }
//     }

//     const bool hasUserTurn = std::any_of(messages.begin(), messages.end(),
//         [](const auto& m) { return m.value("role", "") == "user"; });
//     if (!hasUserTurn) {
//         std::vector<std::string> urls;
//         if (!input.images.empty() && m_cfg.vision) urls = input.images;
//         messages.push_back({{"role", "user"}, {"content", BuildContent(input.text, urls)}});
//     }
//     return messages;
// }



nlohmann::json LlmClient::BuildToolsArray() const
{
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& def : m_specs) {
        arr.push_back({
            {"type", "function"},
            {"function", {
                {"name",        def.name},
                {"description", def.description},
                {"parameters",  def.parameters}
            }}
        });
    }
    return arr;
}

// ---------------------------------------------------------------------------
// Tools
// ---------------------------------------------------------------------------

ITool* LlmClient::FindLocalTool(const std::string& name) const
{
    for (const auto& t : m_localTools)
        if (t->getName() == name) return t.get();
    return nullptr;
}

std::string LlmClient::ExecuteToolCall(const Events::ChatMessage& ev,
                                       const std::string& callId,
                                       const std::string& name,
                                       const std::string& arguments,
                                       StoredToolStep& step)
{
    const std::string resolvedCallId = callId.empty() ? name : callId;

    spdlog::debug("[LlmClient] ExecuteToolCall name='{}' id='{}' argsEmpty={} argsLen={} first32='{}'",
                  name, resolvedCallId, arguments.empty(), arguments.size(), Preview(arguments));

    if (m_onToolCall) {
        Events::ChatToolCall evCall;
        evCall.clientId  = ev.clientId;
        evCall.chatId    = ev.chatId;
        evCall.callId    = resolvedCallId;
        evCall.name      = name;
        evCall.arguments = arguments;
        m_onToolCall(evCall);
    }

    nlohmann::json argsJson;
    try {
        argsJson = nlohmann::json::parse(arguments);
    } catch (const std::exception& e) {
        const std::string err = std::string("Error: bad JSON arguments for tool '")
                              + name + "': " + e.what()
                              + ". Raw arguments: " + Preview(arguments, 200);
        spdlog::warn("[LlmClient] {}", err);

        if (m_onToolResult) {
            Events::ChatToolResult evRes;
            evRes.clientId = ev.clientId;
            evRes.chatId   = ev.chatId;
            evRes.callId   = resolvedCallId;
            evRes.name     = name;
            evRes.result   = err;
            m_onToolResult(evRes);
        }

        step.callId    = resolvedCallId;
        step.name      = name;
        step.arguments = arguments;
        step.result    = err;
        return err;
    }

    std::string result;

    if (ITool* local = FindLocalTool(name)) {
        try {
            result = local->execute(argsJson);
        } catch (const std::exception& e) {
            result = std::string("Error: tool '") + name
                   + "' threw an exception: " + e.what();
            spdlog::error("[LlmClient] local tool '{}' threw: {}", name, e.what());
        } catch (...) {
            result = std::string("Error: tool '") + name
                   + "' threw an unknown exception";
            spdlog::error("[LlmClient] local tool '{}' threw unknown exception", name);
        }
    }
    else if (auto pos = name.find("__"); pos != std::string::npos) {
        const std::string serverId = name.substr(0, pos);
        const std::string toolName = name.substr(pos + 2);

        McpClient* target = nullptr;
        for (const auto& c : m_mcp) {
            if (c && c->GetServerId() == serverId) { target = c.get(); break; }
        }

        if (target) {
            try {
                result = target->CallTool(toolName, argsJson);
            } catch (const std::exception& e) {
                result = std::string("Error: MCP tool '") + name
                       + "' threw: " + e.what();
                spdlog::error("[LlmClient] MCP tool '{}' (server '{}') threw: {}",
                              toolName, serverId, e.what());
            } catch (...) {
                result = std::string("Error: MCP tool '") + name
                       + "' threw unknown exception";
                spdlog::error("[LlmClient] MCP tool '{}' (server '{}') threw unknown exception",
                              toolName, serverId);
            }
        } else {
            spdlog::warn("[LlmClient] MCP server '{}' not found for tool '{}'", serverId, name);
            result = "Error: MCP server '" + serverId + "' not available for tool '" + name + "'";
        }
    }
    else {
        result = "Error: tool '" + name + "' not found (no local tool, no matching MCP namespace)";
    }

    constexpr std::size_t kMaxToolResultBytes = 20 * 1024;
    if (result.size() > kMaxToolResultBytes) {
        const std::size_t originalSize = result.size();
        result.resize(kMaxToolResultBytes);
        result += "\n\n... [Result truncated: " + std::to_string(originalSize)
                + " bytes total, showing first " + std::to_string(kMaxToolResultBytes)
                + ". Use more specific parameters (path/pattern/glob) to narrow the result.]";
        spdlog::warn("[LlmClient] tool '{}' result truncated {} -> {} bytes",
                     name, originalSize, kMaxToolResultBytes);
    }

    if (m_onToolResult) {
        Events::ChatToolResult evRes;
        evRes.clientId = ev.clientId;
        evRes.chatId   = ev.chatId;
        evRes.callId   = resolvedCallId;
        evRes.name     = name;
        evRes.result   = result;
        m_onToolResult(evRes);
    }

    step.callId    = resolvedCallId;
    step.name      = name;
    step.arguments = arguments;
    step.result    = result;

    spdlog::debug("[LlmClient] tool_call done name='{}' id='{}' result={} bytes first32='{}'",
                  name, resolvedCallId, result.size(), Preview(result));
    return result;
}

// FIX: сохранение в стор теперь только для шагов ТЕКУЩЕЙ итерации.
// `collected` остаётся накопительным (уходит в ThinkResult), а в ChatStore
// одним блоком уходят ровно iterSteps этой итерации.
bool LlmClient::ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
                                             const SseAccumulator&        acc,
                                             const std::string&           iterContent,
                                             std::vector<StoredToolStep>& collected,
                                             nlohmann::json&              messages)
{
    constexpr std::size_t kMaxToolsPerIteration = 5;
    constexpr int         kMaxRepeats           = 3;

    spdlog::info("[LlmClient] parsed {} tool_call(s):", acc.toolCalls.size());
    for (const auto& [idx, a] : acc.toolCalls) {
        spdlog::info("[LlmClient]   tc#{} name='{}' id='{}' args_len={} first128='{}'",
                     idx, a.name, a.id, a.arguments.size(), Preview(a.arguments, 128));
    }

    if (acc.toolCalls.size() > kMaxToolsPerIteration) {
        spdlog::warn("[LlmClient] Model generated {} tool_calls in one iteration. "
                     "Capping to {}.",
                     acc.toolCalls.size(), kMaxToolsPerIteration);
    }

    nlohmann::json tcArray = nlohmann::json::array();
    std::size_t keptCount = 0;
    for (const auto& [idx, a] : acc.toolCalls) {
        if (keptCount >= kMaxToolsPerIteration) break;
        ++keptCount;

        tcArray.push_back({
            {"id",   a.id},
            {"type", "function"},
            {"function", {{"name", a.name}, {"arguments", a.arguments}}}
        });
    }

    messages.push_back({
        {"role", "assistant"},
        {"content", iterContent.empty() ? nullptr : nlohmann::json(iterContent)},
        {"tool_calls", tcArray}
    });

    // FIX: шаги ТЕКУЩЕЙ итерации. Именно они уйдут в ChatStore одной записью.
    std::vector<StoredToolStep> iterSteps;
    iterSteps.reserve(acc.toolCalls.size());

    std::size_t executed = 0;
    bool loopDetected = false;

    for (const auto& [idx, a] : acc.toolCalls) {
        if (m_abort) {
            spdlog::info("[LlmClient] aborted during tool execution");
            // Сохраняем то, что успели выполнить до abort.
            if (m_store && !iterSteps.empty())
                m_store->AppendToolExchange(input.chatId, iterContent, iterSteps);
            return false;
        }

        if (executed >= kMaxToolsPerIteration) {
            messages.push_back({
                {"role", "tool"},
                {"tool_call_id", a.id},
                {"content", "Error: tool call skipped — limit of "
                            + std::to_string(kMaxToolsPerIteration)
                            + " tools per iteration exceeded. "
                              "Please proceed step by step: review the results above, "
                              "then call the next tool."}
            });
            continue;
        }

        const std::string sig = a.name + "|" + a.arguments;
        auto& repeatCnt = m_toolCallRepeats[sig];
        ++repeatCnt;

        if (repeatCnt > kMaxRepeats) {
            spdlog::error("[LlmClient] tool-loop detected: '{}' called {} times "
                          "with same args in one turn. Aborting.",
                          a.name, repeatCnt);
            loopDetected = true;

            messages.push_back({
                {"role", "tool"},
                {"tool_call_id", a.id},
                {"content", "Error: You have called '" + a.name + "' with the exact same "
                            "arguments " + std::to_string(repeatCnt) + " times in this turn. "
                            "It failed the first time and will keep failing. "
                            "STOP repeating it. Analyze the previous error or try a different "
                            "approach (e.g., list_dir / find to discover the real structure)."}
            });
            break;
        }

        spdlog::info("[LlmClient] executing tool '{}' (id='{}', repeat={})",
                     a.name, a.id, repeatCnt);

        StoredToolStep step;
        std::string result = ExecuteToolCall(input, a.id, a.name, a.arguments, step);
        spdlog::info("[LlmClient] tool '{}' result={} bytes", a.name, result.size());

        messages.push_back({
            {"role", "tool"},
            {"tool_call_id", a.id},
            {"content", result}
        });

        // Копия в накопительный (для ThinkResult.tools в Chat).
        collected.push_back(step);
        // И в per-iteration вектор (для ChatStore).
        iterSteps.push_back(std::move(step));

        ++executed;
    }

    // FIX: сохраняем ровно текущую итерацию, а не весь накопленный collected.
    if (m_store && !iterSteps.empty())
        m_store->AppendToolExchange(input.chatId, iterContent, iterSteps);

    if (loopDetected) {
        spdlog::warn("[LlmClient] breaking tool loop; turn will be terminated");
        return false;
    }

    return true;
}

// ---------------------------------------------------------------------------
// SSE
// ---------------------------------------------------------------------------

void LlmClient::ConsumeSse(std::string& buffer,
                           SseAccumulator& acc,
                           const std::function<void(const std::string&, Events::DeltaKind)>& emitDelta)
{
    std::size_t pos;
    while ((pos = buffer.find('\n')) != std::string::npos) {
        std::string line = buffer.substr(0, pos);
        buffer.erase(0, pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.rfind("data:", 0) != 0) continue;

        std::string payload = line.substr(5);
        if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);

        if (payload == "[DONE]") continue;

        try {
            auto j = nlohmann::json::parse(payload);

            if (j.contains("usage") && j["usage"].is_object()) {
                const auto& u = j["usage"];
                spdlog::info("[LlmClient] USAGE: prompt={} completion={} total={}",
                             u.value("prompt_tokens", 0),
                             u.value("completion_tokens", 0),
                             u.value("total_tokens", 0));
            }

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

                    if (tc.contains("id") && tc["id"].is_string())
                        a.id = tc["id"].get<std::string>();

                    if (!tc.contains("function") || !tc["function"].is_object()) continue;
                    const auto& fn = tc["function"];

                    if (fn.contains("name") && fn["name"].is_string())
                        a.name = fn["name"].get<std::string>();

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
        } catch (const std::exception& e) {
            spdlog::warn("[LlmClient] SSE parse error: {} | payload='{}'",
                         e.what(), Preview(payload, 200));
        }
    }
}

// ---------------------------------------------------------------------------
// Chat
// ---------------------------------------------------------------------------

LlmClient::ThinkResult LlmClient::Chat(const Events::ChatMessage&       input,
                                       const std::vector<StoredMessage>& history)
{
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
        spdlog::error("[LlmClient] bad base_url '{}' — not parseable", m_cfg.base_url);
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

    nlohmann::json messages    = BuildMessages(input, history);
    nlohmann::json tools_array = BuildToolsArray();

    std::string                 finalContent;
    std::string                 finalReasoning;
    std::vector<StoredToolStep> collected;
    m_abort = false;

    // FIX: сброс счётчиков повторов — РОВНО ОДИН РАЗ на весь turn,
    // до цикла итераций. Раньше стоял внутри цикла и обнулял детект loop'а.
    m_toolCallRepeats.clear();

    try {
        for (int iter = 0; iter < m_cfg.max_tool_iterations; ++iter) {

            if (iter > 0)
                spdlog::warn("[LlmClient] iteration {} of {} started", iter, m_cfg.max_tool_iterations);

            if (m_abort) {
                spdlog::info("[LlmClient] aborted before iteration {} by user request", iter);
                out.isError = true;
                out.content = "Операция прервана пользователем на шаге " + std::to_string(iter);
                return out;
            }

            std::string    buffer;
            std::string    iterContent;
            std::string    iterReasoning;
            SseAccumulator acc;
            bool           stopped = false;

            auto emitDelta = [&](const std::string& chunk, Events::DeltaKind kind) {
                if (chunk.empty()) return;
                if (kind == Events::DeltaKind::Content) iterContent += chunk;
                else                                    iterReasoning += chunk;
                if (!m_onDelta) return;
                Events::ChatDelta d;
                d.clientId = input.clientId;
                d.chatId   = input.chatId;
                d.text     = chunk;
                d.kind     = kind;
                m_onDelta(d);
            };

            auto receiver = [&](const char* data, std::size_t len) -> bool {
                if (m_stop.stop_requested() || m_abort) { stopped = true; return false; }
                buffer.append(data, len);
                ConsumeSse(buffer, acc, emitDelta);
                return true;
            };

            nlohmann::json body = {
                {"model",       m_cfg.model},
                {"messages",    messages},
                {"temperature", m_cfg.temperature},
                {"top_k",           m_cfg.top_k},
                {"top_p",           m_cfg.top_p},
                {"min_p",           m_cfg.min_p},
                {"repeat_penalty",  m_cfg.repeat_penalty},
                {"presence_penalty",m_cfg.presence_penalty},
                {"frequency_penalty",m_cfg.frequency_penalty},
                {"seed",            m_cfg.seed},
                {"repeat_last_n",   m_cfg.repeat_last_n},
                {"max_tokens",      m_cfg.max_tokens},
                {"stream",          true},
                {"stream_options", {
                    {"include_usage", true}
                }}
            };
            if (!tools_array.empty()) body["tools"] = tools_array;

            const std::string body_str =
                body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

            spdlog::debug("[LlmClient] POST chat/completions model='{}' messages={} tools={} body={}B",
                          m_cfg.model, messages.size(), tools_array.size(), body_str.size());

            auto res = cli.Post(pathPrefix + "/v1/chat/completions", headers, body_str,
                                "application/json", receiver);
            if (!res) {
                spdlog::error("[LlmClient] POST failed: {}", httplib::to_string(res.error()));
                out.isError = true;
                out.content = std::string("Ошибка связи с моделью: ") + httplib::to_string(res.error());
                return out;
            }
            if (res->status != 200) {
                spdlog::error("[LlmClient] POST HTTP {} (request={}B) — {}",
                              res->status, body_str.size(),
                              res->body.empty() ? "empty body" : Preview(res->body, 500));
                spdlog::error("[LlmClient] request body (truncated): {}", Preview(body_str, 4000));
                out.isError = true;
                out.content = "Модель вернула HTTP " + std::to_string(res->status)
                              + ": " + Preview(res->body, 300);
                return out;
            }

            finalContent   = iterContent;
            finalReasoning += iterReasoning;

            if (stopped) {
                spdlog::info("[LlmClient] stopped before final answer; content={} bytes",
                             finalContent.size());
                out.content   = std::move(finalContent);
                out.reasoning = std::move(finalReasoning);
                out.tools     = std::move(collected);
                return out;
            }

            if (acc.toolCalls.empty()) {
                spdlog::info("[LlmClient] final answer; content={} bytes reasoning={} bytes",
                             finalContent.size(), finalReasoning.size());
                out.content   = std::move(finalContent);
                out.reasoning = std::move(finalReasoning);
                out.tools     = std::move(collected);
                return out;
            }

            if (!ExecuteToolCallsForIteration(input, acc, iterContent, collected, messages)) {
                spdlog::info("[LlmClient] aborted during tool execution");
                out.content   = std::move(finalContent);
                out.reasoning = std::move(finalReasoning);
                out.tools     = std::move(collected);
                return out;
            }
        }

        spdlog::warn("[LlmClient] exceeded {} tool iterations", m_cfg.max_tool_iterations);
        out.isError = true;
        out.content = "Превышен лимит вызовов инструментов ("
                     + std::to_string(m_cfg.max_tool_iterations) + " итераций)";
    } catch (const std::exception& e) {
        spdlog::error("[LlmClient] Chat threw: {}", e.what());
        out.isError = true;
        out.content = std::string("Ошибка модели/тула: ") + e.what();
        out.reasoning.clear();
        return out;
    }
    return out;
}

} // namespace SHam::Systems