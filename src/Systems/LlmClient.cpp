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
    for (const auto& t : m_localTools)
        m_specs.push_back({t->getName(), t->getDescription(), t->getParameters()});

    // MCP-серверы по порядку подключения. Порядок в specs: локальные -> server 1 -> server 2 ...
    const std::string nsSep = "__";
    for (const auto& client : m_mcp) {
        if (!client) continue;
        const std::string serverId = client->GetServerId();

        // Локальный приоритет: если у какого-то локального тула есть имя, совпадающее с
        // MCP-тулом другого сервера, локальный остаётся в specs (выигрывает в ExecuteToolCall).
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
// Messages / tools
// ---------------------------------------------------------------------------

std::vector<std::string> LlmClient::ResolveImageUrls(const StoredMessage& m,
                                                     const Events::ChatMessage& input,
                                                     bool isCurrentTurn) const
{
    // Текущий turn: картинки уже data-URL, из UI — без round-trip через диск.
    if (isCurrentTurn && !input.images.empty()) {
        if (!m_cfg.vision) {
            spdlog::warn("[LlmClient] text-model '{}' got images — llm.vision off, ignoring",
                         m_cfg.model);
            return {};
        }
        return input.images;
    }

    // Прошлые turns: читаем из хранилища по пути.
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
    const std::size_t promptBudget = (ctxSize > maxTokens + safety)
                                   ? (ctxSize - maxTokens - safety)
                                   : 1024;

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


// эксперементальная!!!!!!!!! не удалять не менять. не напоминать пока не спрошу
// nlohmann::json LlmClient::BuildMessages(const Events::ChatMessage&       input,
//                                         const std::vector<StoredMessage>& history) const
// {
//     nlohmann::json messages = nlohmann::json::array();

//     if (!m_cfg.system_prompt.empty())
//         messages.push_back({{"role", "system"}, {"content", m_cfg.system_prompt}});

//     for (std::size_t i = 0; i < history.size(); ++i) {
//         const auto& m = history[i];

//         // --- user / system ---
//         if (m.role == "user" || m.role == "system") {
//             const bool isCurrentTurn = (m.role == "user") && (i + 1 == history.size());

//             // Если у сообщения есть вложения — для СТАРЫХ turns заменяем их
//             // текстовой заглушкой, чтобы не сжигать n_ctx на base64-картинки.
//             // Для ТЕКУЩЕГО turn'а шлём data-URL как есть.
//             if (!m.attachments.empty()) {
//                 if (isCurrentTurn && m_cfg.vision) {
//                     std::vector<std::string> urls = ResolveImageUrls(m, input, true);
//                     messages.push_back({{"role", m.role}, {"content", BuildContent(m.content, urls)}});
//                 } else {
//                     std::string text = m.content;
//                     for (const auto& p : m.attachments) {
//                         // Имя файла: берём последний компонент пути.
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

//         // --- assistant (может нести tool_calls) ---
//         if (m.role == "assistant") {
//             nlohmann::json msg = {{"role", "assistant"}};
//             msg["content"] = m.content.empty() ? nlohmann::json(nullptr)
//                                                : nlohmann::json(m.content);
//             if (m.toolCalls.is_array() && !m.toolCalls.empty())
//                 msg["tool_calls"] = m.toolCalls;
//             messages.push_back(std::move(msg));
//             continue;
//         }

//         // --- tool (ответ на конкретный tool_call) ---
//         if (m.role == "tool") {
//             messages.push_back({
//                 {"role",         "tool"},
//                 {"tool_call_id", m.toolCallId},
//                 {"content",      m.content}
//             });
//             continue;
//         }

//         // Прочие роли (старые tool_call, reasoning и т.п.) — тихо пропускаем.
//     }

//     // Аварийный путь: если в истории нет ни одного user-сообщения,
//     // добавляем текущий input как user.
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
        // Не валим весь ход — вернём ошибку как результат инструмента,
        // чтобы модель увидела её и могла переформулировать вызов.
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

    // 1. Локальный тул — приоритет.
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
    // 2. MCP: namespace "__".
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
    // 3. Неизвестный тул.
    else {
        result = "Error: tool '" + name + "' not found (no local tool, no matching MCP namespace)";
    }

    // --- Обрезка слишком длинного результата (защита контекста) ---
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


// std::string LlmClient::ExecuteToolCall(const Events::ChatMessage& ev,
//                                        const std::string& callId,
//                                        const std::string& name,
//                                        const std::string& arguments,
//                                        StoredToolStep& step)
// {
//     const std::string resolvedCallId = callId.empty() ? name : callId;

//     spdlog::debug("[LlmClient] ExecuteToolCall name='{}' id='{}' argsEmpty={} argsLen={} first32='{}'",
//                   name, resolvedCallId, arguments.empty(), arguments.size(), Preview(arguments));

//     if (m_onToolCall) {
//         Events::ChatToolCall evCall;
//         evCall.clientId  = ev.clientId;
//         evCall.chatId    = ev.chatId;
//         evCall.callId    = resolvedCallId;
//         evCall.name      = name;
//         evCall.arguments = arguments;
//         m_onToolCall(evCall);
//     }

//     nlohmann::json argsJson;
//     try {
//         argsJson = nlohmann::json::parse(arguments);
//     } catch (const std::exception& e) {
//         // Не валим весь ход — вернём ошибку как результат инструмента,
//         // чтобы модель увидела её и могла переформулировать вызов.
//         const std::string err = std::string("Error: bad JSON arguments for tool '")
//                               + name + "': " + e.what()
//                               + ". Raw arguments: " + Preview(arguments, 200);
//         spdlog::warn("[LlmClient] {}", err);

//         // Всё равно отдаём tool_result в UI, чтобы блок «Инструмент» не завис.
//         if (m_onToolResult) {
//             Events::ChatToolResult evRes;
//             evRes.clientId = ev.clientId;
//             evRes.chatId   = ev.chatId;
//             evRes.callId   = resolvedCallId;
//             evRes.name     = name;
//             evRes.result   = err;
//             m_onToolResult(evRes);
//         }

//         step.callId    = resolvedCallId;
//         step.name      = name;
//         step.arguments = arguments;
//         step.result    = err;
//         return err;
//     }

//     std::string result;

//     // 1. Локальный тул — приоритет.
//     if (ITool* local = FindLocalTool(name)) {
//         try {
//             result = local->execute(argsJson);
//         } catch (const std::exception& e) {
//             result = std::string("Error: tool '") + name
//                    + "' threw an exception: " + e.what();
//             spdlog::error("[LlmClient] local tool '{}' threw: {}", name, e.what());
//         } catch (...) {
//             result = std::string("Error: tool '") + name
//                    + "' threw an unknown exception";
//             spdlog::error("[LlmClient] local tool '{}' threw unknown exception", name);
//         }
//     }
//     // 2. MCP: namespace "__".
//     else if (auto pos = name.find("__"); pos != std::string::npos) {
//         const std::string serverId = name.substr(0, pos);
//         const std::string toolName = name.substr(pos + 2);

//         McpClient* target = nullptr;
//         for (const auto& c : m_mcp) {
//             if (c && c->GetServerId() == serverId) { target = c.get(); break; }
//         }

//         if (target) {
//             try {
//                 result = target->CallTool(toolName, argsJson);
//             } catch (const std::exception& e) {
//                 result = std::string("Error: MCP tool '") + name
//                        + "' threw: " + e.what();
//                 spdlog::error("[LlmClient] MCP tool '{}' (server '{}') threw: {}",
//                               toolName, serverId, e.what());
//             } catch (...) {
//                 result = std::string("Error: MCP tool '") + name
//                        + "' threw unknown exception";
//                 spdlog::error("[LlmClient] MCP tool '{}' (server '{}') threw unknown exception",
//                               toolName, serverId);
//             }
//         } else {
//             spdlog::warn("[LlmClient] MCP server '{}' not found for tool '{}'", serverId, name);
//             result = "Error: MCP server '" + serverId + "' not available for tool '" + name + "'";
//         }
//     }
//     // 3. Неизвестный тул.
//     else {
//         result = "Error: tool '" + name + "' not found (no local tool, no matching MCP namespace)";
//     }

//     // --- Обрезка слишком длинного результата (защита контекста) ---
//     constexpr std::size_t kMaxToolResultBytes = 20 * 1024;
//     if (result.size() > kMaxToolResultBytes) {
//         const std::size_t originalSize = result.size();
//         result.resize(kMaxToolResultBytes);
//         result += "\n\n... [Result truncated: " + std::to_string(originalSize)
//                 + " bytes total, showing first " + std::to_string(kMaxToolResultBytes)
//                 + ". Use more specific parameters (path/pattern/glob) to narrow the result.]";
//         spdlog::warn("[LlmClient] tool '{}' result truncated {} -> {} bytes",
//                      name, originalSize, kMaxToolResultBytes);
//     }

//     if (m_onToolResult) {
//         Events::ChatToolResult evRes;
//         evRes.clientId = ev.clientId;
//         evRes.chatId   = ev.chatId;
//         evRes.callId   = resolvedCallId;
//         evRes.name     = name;
//         evRes.result   = result;
//         m_onToolResult(evRes);
//     }

//     step.callId    = resolvedCallId;
//     step.name      = name;
//     step.arguments = arguments;
//     step.result    = result;

//     spdlog::debug("[LlmClient] tool_call done name='{}' id='{}' result={} bytes first32='{}'",
//                   name, resolvedCallId, result.size(), Preview(result));
//     return result;
// }


bool LlmClient::ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
                                             const SseAccumulator&        acc,
                                             const std::string&           iterContent,
                                             std::vector<StoredToolStep>& collected,
                                             nlohmann::json&              messages)
{
    // =========================================================================
    // ПРЕДОХРАНИТЕЛИ
    // =========================================================================

    // 1. Максимум инструментов за одну итерацию. Модель не должна генерить
    //    97 вызовов разом. Лишние отбрасываем, модели сообщаем.
    constexpr std::size_t kMaxToolsPerIteration = 5;

    // 2. Максимум ПОВТОРОВ одного и того же вызова (name + arguments) за turn.
    //    Если модель 3 раза вызвала одно и то же — она зациклилась.
    constexpr int kMaxRepeats = 3;

    // =========================================================================
    // ЛОГ ВХОДА
    // =========================================================================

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

    // =========================================================================
    // ASSISTANT-СООБЩЕНИЕ С TOOL_CALLS (обрезаем до лимита)
    // =========================================================================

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

    // =========================================================================
    // ВЫПОЛНЕНИЕ
    // =========================================================================

    std::size_t executed = 0;
    bool loopDetected = false;

    for (const auto& [idx, a] : acc.toolCalls) {
        if (m_abort) {
            spdlog::info("[LlmClient] aborted during tool execution");
            return false;
        }

        // Обрезаем по лимиту за итерацию.
        if (executed >= kMaxToolsPerIteration) {
            // Модель сгенерировала больше, чем разрешено. Добавляем tool-ответ
            // на "осиротевший" id, чтобы не рвать структуру.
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

        // --- Детект зацикливания ---
        const std::string sig = a.name + "|" + a.arguments;
        auto& repeatCnt = m_toolCallRepeats[sig];
        ++repeatCnt;

        if (repeatCnt > kMaxRepeats) {
            spdlog::error("[LlmClient] tool-loop detected: '{}' called {} times "
                          "with same args in one turn. Aborting.",
                          a.name, repeatCnt);
            loopDetected = true;

            // Сообщаем модели, чтобы она поняла, что застряла.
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

        collected.push_back(std::move(step));
        ++executed;
    }

    // =========================================================================
    // СОХРАНЕНИЕ В БД
    // =========================================================================

    if (m_store && !collected.empty())
        m_store->AppendToolExchange(input.chatId, iterContent, collected);

    // Если поймали loop — возвращаем false, чтобы Chat прервал turn.
    if (loopDetected) {
        spdlog::warn("[LlmClient] breaking tool loop; turn will be terminated");
        return false;
    }

    return true;
}

// bool LlmClient::ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
//                                              const SseAccumulator&        acc,
//                                              const std::string&           iterContent,
//                                              std::vector<StoredToolStep>& collected,
//                                              nlohmann::json&              messages)
// {
//     spdlog::info("[LlmClient] parsed {} tool_call(s):", acc.toolCalls.size());
//     for (const auto& [idx, a] : acc.toolCalls) {
//         spdlog::info("[LlmClient]   tc#{} name='{}' id='{}' args_len={} first128='{}'",
//                      idx, a.name, a.id, a.arguments.size(), Preview(a.arguments, 128));
//     }

//     // assistant-сообщение с tool_calls (обязательно для API).
//     nlohmann::json tcArray = nlohmann::json::array();
//     for (const auto& [idx, a] : acc.toolCalls) {
//         tcArray.push_back({
//             {"id",   a.id},
//             {"type", "function"},
//             {"function", {{"name", a.name}, {"arguments", a.arguments}}}
//         });
//     }
//     messages.push_back({
//         {"role", "assistant"},
//         {"content", iterContent.empty() ? nullptr : nlohmann::json(iterContent)},
//         {"tool_calls", tcArray}
//     });

//     // Идём по map-у в порядке ключей и кладём step-ы в vector последовательно —
//     // не полагаемся на то, что index из SSE совпадает с индексом в vector.
//     for (const auto& [idx, a] : acc.toolCalls) {
//         if (m_abort) return false;

//         spdlog::info("[LlmClient] executing tool '{}' (id='{}')", a.name, a.id);

//         StoredToolStep step;
//         std::string result = ExecuteToolCall(input, a.id, a.name, a.arguments, step);
//         spdlog::info("[LlmClient] tool '{}' result={} bytes", a.name, result.size());

//         messages.push_back({
//             {"role", "tool"},
//             {"tool_call_id", a.id},
//             {"content", result}
//         });

//         collected.push_back(std::move(step));
//     }

//     // Сохраняем весь обмен одним блоком: assistant(tool_calls) + tool-ответы.
//     if (m_store && !collected.empty())
//         m_store->AppendToolExchange(input.chatId, iterContent, collected);

//     return true;
// }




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

        // [DONE] пропускаем: соединение всё равно закроется сервером,
        // ContentReceiver продолжает читать до EOF.
        if (payload == "[DONE]") continue;

        try {
            auto j = nlohmann::json::parse(payload);

// Внутри ConsumeSse, после парсинга payload:
if (j.contains("usage") && j["usage"].is_object()) {
    const auto& u = j["usage"];
    const auto promptTok = static_cast<std::size_t>(u.value("prompt_tokens", 0));
    spdlog::info("[LlmClient] USAGE: prompt={} completion={} total={}",
                 promptTok,
                 u.value("completion_tokens", 0),
                 u.value("total_tokens", 0));

    // Запоминаем точное значение — оно понадобится для расчёта бюджета
    // в следующем запросе.
    if (promptTok > 0)
        m_lastPromptTokens.store(promptTok, std::memory_order_relaxed);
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

                    // Аргументы: строка (норма OpenAI) или объект/массив — нормализуем к строке.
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

    try {
        for (int iter = 0; iter < m_cfg.max_tool_iterations; ++iter) {

            if (iter > 0)
                spdlog::warn("[LlmClient] iteration {} of {} started", iter, m_cfg.max_tool_iterations);

            // Сброс счётчиков повторных вызовов в начале каждого turn'а.
            m_toolCallRepeats.clear();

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
                // false = httplib аварийно завершит запрос с Error::Canceled.
                // Возвращаем false ТОЛЬКО при явном shutdown/stop.
                if (m_stop.stop_requested() || m_abort) { stopped = true; return false; }
                buffer.append(data, len);
                ConsumeSse(buffer, acc, emitDelta);
                return true;
            };

            nlohmann::json body = {
                {"model",       m_cfg.model},
                {"messages",    messages},
                {"temperature", m_cfg.temperature},
                // Параметры сэмплирования (ключи совпадают с llama-server).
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
// DEBUG: дампить полный запрос на диск для разбора 400-х ошибок.
// {
//     static std::atomic<int> dumpCounter{0};
//     std::ofstream dump("debug_last_request.json", std::ios::trunc);
//     if (dump) dump << body_str;
//     spdlog::debug("[LlmClient] request body dumped to debug_last_request.json ({}B)", body_str.size());
// }
            auto res = cli.Post(pathPrefix + "/v1/chat/completions", headers, body_str,
                                "application/json", receiver);
            if (!res) {
                spdlog::error("[LlmClient] POST failed: {}", httplib::to_string(res.error()));
                out.isError = true;
                out.content = std::string("Ошибка связи с моделью: ") + httplib::to_string(res.error());
                return out;
            }
            if (res->status != 200) {
                // Тело запроса/ответа может быть огромным (base64 в image_url) — обрезаем.
                spdlog::error("[LlmClient] POST HTTP {} (request={}B) — {}",
                              res->status, body_str.size(),
                              res->body.empty() ? "empty body" : Preview(res->body, 500));
                spdlog::error("[LlmClient] request body (truncated): {}", Preview(body_str, 4000));
                out.isError = true;
                out.content = "Модель вернула HTTP " + std::to_string(res->status)
                              + ": " + Preview(res->body, 300);
                return out;
            }

            // Финальный content берём только из последней итерации — это финальный ответ модели;
            // промежуточный текст уже отправлен UI через delta, повторно его не нужно накапливать.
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