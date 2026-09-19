#include "Systems/AgentSystem.h"
#include "Events/ChatEvents.h"
#include "Core/Config.h"
#include "Core/SystemManager.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Systems {

AgentSystem::~AgentSystem()
{
    Shutdown();
}

bool AgentSystem::Init(Core::SystemContext& ctx)
{
    m_events = &ctx.events;
    m_store  = ctx.systems.Get<ChatStore>();
    if (!m_store) {
        spdlog::error("[AgentSystem] ChatStore not found");
        return false;
    }

    m_llmEnabled   = ctx.config.Get<bool>("llm.enabled", false);
    m_baseUrl      = ctx.config.Get<std::string>("llm.base_url", "http://localhost:11434");
    m_apiKey       = ctx.config.Get<std::string>("llm.api_key", "");
    m_model        = ctx.config.Get<std::string>("llm.model", "llama3");
    m_systemPrompt = ctx.config.Get<std::string>("llm.system_prompt",
                        "Ты — SHam, полезный AI-ассистент. Отвечай кратко и по делу.");
    m_timeoutSec   = ctx.config.Get<int>("llm.timeout_sec", 120);
    m_maxTokens    = ctx.config.Get<int>("llm.max_tokens", 2048);
    m_temperature  = ctx.config.Get<double>("llm.temperature", 0.7);

// после чтения конфига:
const bool mcpEnabled = ctx.config.Get<bool>("mcp.enabled", false);
const std::string mcpUrl = ctx.config.Get<std::string>("mcp.server_url", "");
if (mcpEnabled && !mcpUrl.empty()) {
    m_mcpClient = std::make_unique<McpClient>();
    if (m_mcpClient->Connect(mcpUrl)) {
        spdlog::info("[AgentSystem] MCP connected: {} tools", 
                     m_mcpClient->GetTools().size());
    } else {
        spdlog::warn("[AgentSystem] MCP connection failed, continuing without tools");
        m_mcpClient.reset();
    }
}

    m_subToken = m_events->Subscribe<Events::ChatMessage>(
        [this](const Events::ChatMessage& ev) { OnChatMessage(ev); });

    m_worker = std::jthread([this](std::stop_token st) { WorkerLoop(st); });

    if (m_llmEnabled) {
        spdlog::info("[AgentSystem] LLM enabled: base_url='{}' model='{}' (streaming)",
                     m_baseUrl, m_model);
    } else {
        spdlog::warn("[AgentSystem] LLM disabled in config — using echo mode");
    }
    spdlog::info("[AgentSystem] Ready");
    return true;
}

void AgentSystem::Shutdown()
{
    if (m_worker.joinable()) {
        m_worker.request_stop();
        m_tasksCv.notify_all();
        m_worker.join();
    }
    if (m_events && m_subToken) {
        m_events->Unsubscribe(m_subToken);
        m_subToken = 0;
    }
    m_events = nullptr;
}

void AgentSystem::OnChatMessage(const Events::ChatMessage& ev)
{
    {
        std::lock_guard lk(m_tasksMtx);
        m_tasks.push(ev);
    }
    m_tasksCv.notify_one();
}

void AgentSystem::WorkerLoop(std::stop_token st)
{
    while (!st.stop_requested()) {
        Events::ChatMessage task;
        {
            std::unique_lock lk(m_tasksMtx);
            m_tasksCv.wait(lk, [&] {
                return !m_tasks.empty() || st.stop_requested();
            });
            if (st.stop_requested()) break;
            task = std::move(m_tasks.front());
            m_tasks.pop();
        }
        HandleTask(task);
    }
}

void AgentSystem::HandleTask(const Events::ChatMessage& ev)
{
    spdlog::info("[AgentSystem] <- client={} chat={} text='{}'",
                 ev.clientId, ev.chatId, ev.text);

    if (m_store) {
        m_store->AppendMessage(ev.chatId, "user", ev.text);
        m_store->AutoTitle(ev.chatId, ev.text);
    }

    // Сигнал «начал» — пустой delta, клиент создаст живой пузырь.
    if (m_events) {
        Events::ChatDelta start;
        start.clientId = ev.clientId;
        start.chatId   = ev.chatId;
        m_events->Emit(std::move(start));
    }

    std::vector<StoredMessage> history;
    if (m_store) {
        if (auto c = m_store->Get(ev.chatId)) history = c->messages;
    }

    ThinkResult result;
    if (!m_llmEnabled) {
        result.content = "Эхо от SHam: " + ev.text;
    } else {
        result = ThinkStreaming(ev, history);
    }

    if (m_store && !result.isError && !result.content.empty()) {
        m_store->AppendMessage(ev.chatId, "assistant", result.content);
    }

    Events::ChatResponse resp;
    resp.clientId  = ev.clientId;
    resp.chatId    = ev.chatId;
    resp.text      = std::move(result.content);
    resp.reasoning = std::move(result.reasoning);
    resp.isError   = result.isError;
    if (m_events) {
        m_events->Emit(std::move(resp));
        m_events->Emit(Events::ChatListChanged{});
    }
}

// первая без мыслий версия
// AgentSystem::ThinkResult AgentSystem::ThinkStreaming(
//     const Events::ChatMessage& ev,
//     const std::vector<StoredMessage>& history)
// {
//     ThinkResult out;

//     // --- Разбор base_url ---
//     std::string scheme = "http", host, pathPrefix;
//     int port = 80;
//     std::string url = m_baseUrl;
//     if (auto p = url.find("://"); p != std::string::npos) {
//         scheme = url.substr(0, p); url = url.substr(p + 3);
//     }
//     if (auto s = url.find('/'); s != std::string::npos) {
//         pathPrefix = url.substr(s); url = url.substr(0, s);
//     }
//     if (auto c = url.find(':'); c != std::string::npos) {
//         host = url.substr(0, c);
//         try { port = std::stoi(url.substr(c + 1)); }
//         catch (...) { out.isError = true; out.content = "Некорректный llm.base_url"; return out; }
//     } else {
//         host = url; port = (scheme == "https") ? 443 : 80;
//     }

//     httplib::Client cli(scheme + "://" + host + ":" + std::to_string(port));
//     cli.set_connection_timeout(10, 0);
//     cli.set_read_timeout(m_timeoutSec, 0);
//     cli.set_write_timeout(30, 0);

//     httplib::Headers headers;
//     headers.emplace("Content-Type", "application/json");
//     if (!m_apiKey.empty()) headers.emplace("Authorization", "Bearer " + m_apiKey);

//     // --- Начальная история ---
//     nlohmann::json messages = nlohmann::json::array();
//     if (!m_systemPrompt.empty())
//         messages.push_back({{"role", "system"}, {"content", m_systemPrompt}});

//     for (const auto& m : history) {
//         if (m.role != "user" && m.role != "assistant" && m.role != "system") continue;
//         messages.push_back({{"role", m.role}, {"content", m.content}});
//     }
//     if (messages.empty() ||
//         (messages.size() == 1 && messages[0].value("role", "") == "system"))
//     {
//         messages.push_back({{"role", "user"}, {"content", ev.text}});
//     }

//     // --- Инструменты из MCP (если подключены) ---
//     nlohmann::json tools_array = nlohmann::json::array();
//     if (m_mcpClient) {
//         for (const auto& tool : m_mcpClient->GetTools()) {
//             tools_array.push_back({
//                 {"type", "function"},
//                 {"function", {
//                     {"name",        tool.name},
//                     {"description", tool.description},
//                     {"parameters",  tool.input_schema}
//                 }}
//             });
//         }
//     }

//     const std::string endpoint = pathPrefix + "/v1/chat/completions";

//     // --- Цикл вызова инструментов ---
//     constexpr int kMaxIterations = 10;
//     std::string finalContent;
//     std::string finalReasoning;

//     for (int iter = 0; iter < kMaxIterations; ++iter) {
//         nlohmann::json body = {
//             {"model",       m_model},
//             {"messages",    messages},
//             {"temperature", m_temperature},
//             {"max_tokens",  m_maxTokens},
//             {"stream",      false}   // без стриминга — так проще с tool_calls
//         };
//         if (!tools_array.empty()) body["tools"] = tools_array;

//         spdlog::debug("[AgentSystem] Iter {}: POST {} (messages={}, tools={})",
//                       iter, endpoint, messages.size(), tools_array.size());

//         auto res = cli.Post(endpoint, headers, body.dump(), "application/json");
//         if (!res) {
//             out.isError = true;
//             out.content = std::string("Ошибка связи с моделью: ")
//                         + httplib::to_string(res.error());
//             return out;
//         }
//         if (res->status != 200) {
//             out.isError = true;
//             out.content = "Модель вернула HTTP " + std::to_string(res->status)
//                         + ": " + res->body.substr(0, 300);
//             return out;
//         }

//         nlohmann::json j;
//         try { j = nlohmann::json::parse(res->body); }
//         catch (const std::exception& e) {
//             out.isError = true;
//             out.content = std::string("Ошибка разбора ответа: ") + e.what();
//             return out;
//         }

//         if (!j.contains("choices") || j["choices"].empty()) {
//             out.isError = true;
//             out.content = "Пустой ответ от модели";
//             return out;
//         }
//         auto& message = j["choices"][0]["message"];

//         // --- Есть вызовы инструментов? ---
//         if (message.contains("tool_calls") && message["tool_calls"].is_array()
//             && !message["tool_calls"].empty())
//         {
//             // 1. Кладём ответ модели в историю (обязательно! там tool_calls)
//             messages.push_back(message);

//             // 2. Выполняем каждый вызов
//             for (auto& tc : message["tool_calls"]) {
//                 std::string callId   = tc.value("id", "");
//                 std::string name     = tc["function"].value("name", "");
//                 std::string argsStr  = tc["function"].value("arguments", "{}");

//                 spdlog::info("[AgentSystem] Tool call: {} ({})", name, argsStr);

//                 // Событие в UI
//                 Events::ChatToolCall evCall;
//                 evCall.clientId  = ev.clientId;
//                 evCall.chatId    = ev.chatId;
//                 evCall.callId    = callId;
//                 evCall.name      = name;
//                 evCall.arguments = argsStr;
//                 if (m_events) m_events->Emit(std::move(evCall));

//                 // Сам вызов
//                 std::string resultStr;
//                 if (m_mcpClient) {
//                     nlohmann::json argsJson;
//                     try { argsJson = nlohmann::json::parse(argsStr); }
//                     catch (...) { argsJson = nlohmann::json::object(); }
//                     resultStr = m_mcpClient->CallTool(name, argsJson);
//                 } else {
//                     resultStr = "Error: MCP client not connected";
//                 }

//                 // Событие с результатом
//                 Events::ChatToolResult evRes;
//                 evRes.clientId = ev.clientId;
//                 evRes.chatId   = ev.chatId;
//                 evRes.callId   = callId;
//                 evRes.name     = name;
//                 evRes.result   = resultStr;
//                 if (m_events) m_events->Emit(std::move(evRes));

//                 // 3. Результат в историю с ролью "tool"
//                 messages.push_back({
//                     {"role",         "tool"},
//                     {"tool_call_id", callId},
//                     {"content",      resultStr}
//                 });
//             }

//             // Крутим цикл ещё раз — отправим результаты модели
//             continue;
//         }

//         // --- Нет вызовов — финальный ответ ---
//         finalContent   = message.value("content", "");
//         finalReasoning = message.value("reasoning_content",
//                           message.value("reasoning", ""));

//         // Эмитим как одну большую дельту, чтобы UI ожил
//         if (!finalContent.empty()) {
//             Events::ChatDelta d;
//             d.clientId = ev.clientId;
//             d.chatId   = ev.chatId;
//             d.text     = finalContent;
//             d.kind     = Events::DeltaKind::Content;
//             if (m_events) m_events->Emit(std::move(d));
//         }
//         if (!finalReasoning.empty()) {
//             Events::ChatDelta d;
//             d.clientId = ev.clientId;
//             d.chatId   = ev.chatId;
//             d.text     = finalReasoning;
//             d.kind     = Events::DeltaKind::Reasoning;
//             if (m_events) m_events->Emit(std::move(d));
//         }

//         out.content   = finalContent;
//         out.reasoning = finalReasoning;
//         return out;
//     }

//     out.isError = true;
//     out.content = "Превышен лимит вызовов инструментов (10 итераций)";
//     return out;
// }
AgentSystem::ThinkResult AgentSystem::ThinkStreaming(
    const Events::ChatMessage& ev,
    const std::vector<StoredMessage>& history)
{
    ThinkResult out;

    // --- Разбор base_url (без изменений) ---
    std::string scheme = "http", host, pathPrefix;
    int port = 80;
    std::string url = m_baseUrl;
    if (auto p = url.find("://"); p != std::string::npos) {
        scheme = url.substr(0, p); url = url.substr(p + 3);
    }
    if (auto s = url.find('/'); s != std::string::npos) {
        pathPrefix = url.substr(s); url = url.substr(0, s);
    }
    if (auto c = url.find(':'); c != std::string::npos) {
        host = url.substr(0, c);
        try { port = std::stoi(url.substr(c + 1)); }
        catch (...) { out.isError = true; out.content = "Некорректный llm.base_url"; return out; }
    } else {
        host = url; port = (scheme == "https") ? 443 : 80;
    }

    httplib::Client cli(scheme + "://" + host + ":" + std::to_string(port));
    cli.set_connection_timeout(10, 0);
    cli.set_read_timeout(m_timeoutSec, 0);
    cli.set_write_timeout(30, 0);

    httplib::Headers headers;
    headers.emplace("Accept", "text/event-stream");
    if (!m_apiKey.empty()) headers.emplace("Authorization", "Bearer " + m_apiKey);

    // --- История ---
    nlohmann::json messages = nlohmann::json::array();
    if (!m_systemPrompt.empty())
        messages.push_back({{"role", "system"}, {"content", m_systemPrompt}});

    for (const auto& m : history) {
        if (m.role != "user" && m.role != "assistant" && m.role != "system") continue;
        messages.push_back({{"role", m.role}, {"content", m.content}});
    }
    if (messages.empty() ||
        (messages.size() == 1 && messages[0].value("role", "") == "system"))
    {
        messages.push_back({{"role", "user"}, {"content", ev.text}});
    }

    // --- Инструменты ---
    nlohmann::json tools_array = nlohmann::json::array();
    if (m_mcpClient) {
        for (const auto& tool : m_mcpClient->GetTools()) {
            tools_array.push_back({
                {"type", "function"},
                {"function", {
                    {"name",        tool.name},
                    {"description", tool.description},
                    {"parameters",  tool.input_schema}
                }}
            });
        }
    }

    const std::string endpoint = pathPrefix + "/v1/chat/completions";
    constexpr int kMaxIterations = 10;

    std::string finalContent;
    std::string finalReasoning;

    for (int iter = 0; iter < kMaxIterations; ++iter) {
        nlohmann::json body = {
            {"model",       m_model},
            {"messages",    messages},
            {"temperature", m_temperature},
            {"max_tokens",  m_maxTokens},
            {"stream",      true}          // <-- вернули стриминг
        };
        if (!tools_array.empty()) body["tools"] = tools_array;

        spdlog::debug("[AgentSystem] Iter {}: POST {} stream=true tools={}",
                      iter, endpoint, tools_array.size());

        // --- Аккумуляторы на этот запрос ---
        std::string buffer;
        std::string iterContent;      // текст этого шага
        std::string iterReasoning;    // reasoning этого шага

        struct ToolCallAcc {
            std::string id;
            std::string name;
            std::string arguments;
        };
        std::map<int, ToolCallAcc> toolCalls;
        bool aborted = false;

        auto emitDelta = [&](const std::string& chunk, Events::DeltaKind kind) {
            if (chunk.empty()) return;
            if (kind == Events::DeltaKind::Content) iterContent += chunk;
            else                                    iterReasoning += chunk;

            Events::ChatDelta d;
            d.clientId = ev.clientId;
            d.chatId   = ev.chatId;
            d.text     = chunk;
            d.kind     = kind;
            if (m_events) m_events->Emit(std::move(d));
        };

        auto receiver = [&](const char* data, std::size_t len) -> bool {
            if (m_worker.get_stop_token().stop_requested()) {
                aborted = true;
                return false;
            }
            buffer.append(data, len);

            std::size_t pos;
            while ((pos = buffer.find('\n')) != std::string::npos) {
                std::string line = buffer.substr(0, pos);
                buffer.erase(0, pos + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) continue;
                if (line.rfind("data:", 0) != 0) continue;

                std::string payload = line.substr(5);
                if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);
                if (payload == "[DONE]") return true;

                try {
                    auto j = nlohmann::json::parse(payload);
                    if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty())
                        continue;

                    const auto& delta = j["choices"][0].value("delta", nlohmann::json::object());
                    if (!delta.is_object()) continue;

                    // 1. Текстовый контент
                    if (delta.contains("content") && delta["content"].is_string()) {
                        emitDelta(delta["content"].get<std::string>(),
                                  Events::DeltaKind::Content);
                    }
                    // 2. Reasoning (Ornith-1.5, DeepSeek-R1)
                    else if (delta.contains("reasoning_content")
                             && delta["reasoning_content"].is_string()) {
                        emitDelta(delta["reasoning_content"].get<std::string>(),
                                  Events::DeltaKind::Reasoning);
                    }
                    else if (delta.contains("reasoning") && delta["reasoning"].is_string()) {
                        emitDelta(delta["reasoning"].get<std::string>(),
                                  Events::DeltaKind::Reasoning);
                    }

                    // 3. Tool calls — накапливаем
                    if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                        for (const auto& tc : delta["tool_calls"]) {
                            const int idx = tc.value("index", 0);
                            auto& acc = toolCalls[idx];
                            if (tc.contains("id") && tc["id"].is_string())
                                acc.id = tc["id"].get<std::string>();
                            if (tc.contains("function") && tc["function"].is_object()) {
                                const auto& fn = tc["function"];
                                if (fn.contains("name") && fn["name"].is_string())
                                    acc.name = fn["name"].get<std::string>();
                                if (fn.contains("arguments") && fn["arguments"].is_string())
                                    acc.arguments += fn["arguments"].get<std::string>();
                            }
                        }
                    }
                } catch (const std::exception& e) {
                    spdlog::debug("[AgentSystem] SSE parse skip: {} | '{}'",
                                  e.what(), payload.substr(0, 200));
                }
            }
            return true;
        };

        auto res = cli.Post(endpoint, headers, body.dump(), "application/json", receiver);
        if (!res) {
            out.isError = true;
            out.content = std::string("Ошибка связи с моделью: ")
                        + httplib::to_string(res.error());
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

        // --- Есть tool calls? ---
        if (!toolCalls.empty()) {
            // Собираем assistant-сообщение с tool_calls (обязательно для API)
            nlohmann::json tcArray = nlohmann::json::array();
            for (auto& [idx, acc] : toolCalls) {
                tcArray.push_back({
                    {"id",   acc.id},
                    {"type", "function"},
                    {"function", {
                        {"name",      acc.name},
                        {"arguments", acc.arguments}
                    }}
                });
            }
            nlohmann::json assistantMsg = {
                {"role",       "assistant"},
                {"content",    iterContent.empty() ? nullptr : nlohmann::json(iterContent)},
                {"tool_calls", tcArray}
            };
            messages.push_back(assistantMsg);

            // Выполняем каждый инструмент
            for (auto& [idx, acc] : toolCalls) {
                spdlog::info("[AgentSystem] Tool call: {} ({})", acc.name, acc.arguments);

                Events::ChatToolCall evCall;
                evCall.clientId  = ev.clientId;
                evCall.chatId    = ev.chatId;
                evCall.callId    = acc.id;
                evCall.name      = acc.name;
                evCall.arguments = acc.arguments;
                if (m_events) m_events->Emit(std::move(evCall));

                std::string resultStr;
                if (m_mcpClient) {
                    nlohmann::json argsJson;
                    try { argsJson = nlohmann::json::parse(acc.arguments); }
                    catch (...) { argsJson = nlohmann::json::object(); }
                    resultStr = m_mcpClient->CallTool(acc.name, argsJson);
                } else {
                    resultStr = "Error: MCP client not connected";
                }

                Events::ChatToolResult evRes;
                evRes.clientId = ev.clientId;
                evRes.chatId   = ev.chatId;
                evRes.callId   = acc.id;
                evRes.name     = acc.name;
                evRes.result   = resultStr;
                if (m_events) m_events->Emit(std::move(evRes));

                messages.push_back({
                    {"role",         "tool"},
                    {"tool_call_id", acc.id},
                    {"content",      resultStr}
                });
            }

            // Копим финальный ответ из всех итераций
            if (!iterContent.empty())   finalContent   += iterContent;
            if (!iterReasoning.empty()) finalReasoning += iterReasoning;

            continue;   // крутим цикл
        }

        // --- Нет tool calls — это финальный ответ ---
        finalContent   += iterContent;
        finalReasoning += iterReasoning;
        out.content    = finalContent;
        out.reasoning  = finalReasoning;
        return out;
    }

    out.isError = true;
    out.content = "Превышен лимит вызовов инструментов (10 итераций)";
    return out;
}

} // namespace SHam::Systems