#include "Systems/WebSocketServer.h"
#include "Core/SystemManager.h"
#include "Core/Config.h"
#include "Core/Log.h"
#include "Llm/LlmEngine.h"
#include "Systems/ChatStore.h"
#include "Systems/ChatJson.h"
#include "Systems/AgentSystem.h"
#include "ApprovalManager.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <functional>

namespace {

// Безопасный дамп JSON: невалидный UTF-8 заменяется, а не бросает исключение.
inline std::string SafeDump(const nlohmann::json& j, int indent = -1)
{
    return j.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace);
}

// Логирует размер картинок из UI: сколько шт. и сколько байт total.
void logChatImages(const std::string& clientId, const std::string& chatId,
                   const std::vector<std::string>& images)
{
    std::size_t bytes = 0;
    for (const auto& u : images) bytes += u.size();
    spdlog::info("[WS] {} chat={} images={} bytes={}",
                 clientId, chatId, images.size(), bytes);
}

std::atomic<std::uint64_t> g_nextClientId{1};

} // namespace

namespace SHam::Systems {

void WebSocketServerDeleter::operator()(httplib::Server* p) const noexcept
{
    delete p;
}

std::string WebSocketServer::MakeClientId()
{
    const std::string id = "c" + std::to_string(g_nextClientId.fetch_add(1, std::memory_order_relaxed));
    // spdlog::info("[TRACE] WebSocketServer::MakeClientId: generated {}", id);
    return id;
}

WebSocketServer::~WebSocketServer()
{
    spdlog::info("[TRACE] WebSocketServer::~WebSocketServer() entered");
    Shutdown();
}

bool WebSocketServer::Init(Core::SystemContext& ctx)
{
    spdlog::info("[TRACE] WebSocketServer::Init() entered");
    try {
        if (!ctx.config.Get<bool>("ws.enabled", true)) {
            spdlog::info("[WebSocketServer] Disabled in config");
            spdlog::info("[TRACE] WebSocketServer::Init() exited");
            return true;
        }

        m_host = ctx.config.Get<std::string>("ws.host", "0.0.0.0");
        m_port = ctx.config.Get<int>("ws.port", 8081);
        if (m_port <= 0 || m_port > 65535) {
            spdlog::error("[WebSocketServer] Invalid ws.port: {}", m_port);
            spdlog::info("[TRACE] WebSocketServer::Init() exited");
            return false;
        }

        m_path = ctx.config.Get<std::string>("ws.path", "/ws");
        if (m_path.empty() || m_path.front() != '/') {
            spdlog::error("[WebSocketServer] Invalid ws.path: '{}'", m_path);
            spdlog::info("[TRACE] WebSocketServer::Init() exited");
            return false;
        }

        // --- Сохраняем ссылки на контекст ДО первого использования ---
        m_systems = &ctx.systems;
        m_events  = &ctx.events;
        if (auto* agent = m_systems->Get<SHam::Systems::AgentSystem>())
            m_llmEngine = agent->Engine();

        // --- Подписки на события ---
        m_subToken = m_events->Subscribe<Events::ChatResponse>(
            [this](const Events::ChatResponse& ev) { OnChatResponse(ev); });

        m_deltaToken = m_events->Subscribe<Events::ChatDelta>(
            [this](const Events::ChatDelta& ev) { OnChatDelta(ev); });

        m_listToken = m_events->Subscribe<Events::ChatListChanged>(
            [this](const Events::ChatListChanged& ev) { OnChatListChanged(ev); });

        m_toolCallToken = m_events->Subscribe<Events::ChatToolCall>(
            [this](const Events::ChatToolCall& ev) {
                nlohmann::json j = {
                    {"type", "tool_call"},
                    {"payload", {
                        {"chatId",    ev.chatId},
                        {"callId",    ev.callId},
                        {"name",      ev.name},
                        {"arguments", ev.arguments}
                    }}
                };
                Enqueue(ev.clientId, SafeDump(j));
            });

        m_toolResultToken = m_events->Subscribe<Events::ChatToolResult>(
            [this](const Events::ChatToolResult& ev) {
                nlohmann::json j = {
                    {"type", "tool_result"},
                    {"payload", {
                        {"chatId", ev.chatId},
                        {"callId", ev.callId},
                        {"name",   ev.name},
                        {"result", ev.result}
                    }}
                };
                Enqueue(ev.clientId, SafeDump(j));
            });

        m_usageToken = m_events->Subscribe<Events::ChatUsage>(
            [this](const Events::ChatUsage& ev) {
                nlohmann::json j = {
                    {"type", "usage"},
                    {"payload", {
                        {"chatId", ev.chatId},
                        {"n_ctx",  ev.n_ctx},
                        {"used",   ev.used},
                        {"pct",    ev.pct},
                        {"ok",     ev.ok}
                    }}
                };
                Enqueue(ev.clientId, SafeDump(j));
            });

        m_approvalToken = m_events->Subscribe<Events::ChatToolApprovalRequest>(
            [this](const Events::ChatToolApprovalRequest& ev) {
                nlohmann::json j = {
                    {"type", "tool_approval_request"},
                    {"payload", {
                        {"chatId",    ev.chatId},
                        {"callId",    ev.callId},
                        {"name",      ev.name},
                        {"arguments", ev.arguments}
                    }}
                };
                Enqueue(ev.clientId, SafeDump(j));
            });

        // --- HTTP-сервер с WebSocket-эндпоинтом ---
        m_server.reset(new httplib::Server());

        m_server->WebSocket(m_path,
            [this](const httplib::Request& req, httplib::ws::WebSocket& ws)
            {
                const std::string id = MakeClientId();
                RunClient(id, req.remote_addr, ws);
            });

        if (!m_server->bind_to_port(m_host, m_port)) {
            spdlog::error("[WebSocketServer] Failed to bind {}:{}", m_host, m_port);
            m_server.reset();
            spdlog::info("[TRACE] WebSocketServer::Init() exited");
            return false;
        }

        spdlog::info("[TRACE] WebSocketServer::Init: bound ws://{}:{}{}", m_host, m_port, m_path);

        // --- Поток-слушатель ---
        m_thread = std::jthread([this](std::stop_token) {
            spdlog::info("[WebSocketServer] Listening on ws://{}:{}{}",
                         m_host, m_port, m_path);
            m_server->listen_after_bind();
            spdlog::info("[WebSocketServer] Listener stopped");
        });

        spdlog::info("[TRACE] WebSocketServer::Init() exited");
        return true;
    } catch (const std::exception& e) {
        spdlog::critical("[TRACE] WebSocketServer::Init threw: {}", e.what());
        Core::Log::Flush();
        return false;
    } catch (...) {
        spdlog::critical("[TRACE] WebSocketServer::Init threw unknown exception");
        Core::Log::Flush();
        return false;
    }
}

void WebSocketServer::Shutdown()
{
    spdlog::info("[TRACE] WebSocketServer::Shutdown() entered");
    try {
        // Сначала отписываемся от всех событий — чтобы колбэки не дёрнули
        // нас после разрушения.
        if (m_events) {
            spdlog::info("[TRACE] WebSocketServer::Shutdown: unsubscribing events");
            if (m_subToken)        { m_events->Unsubscribe(m_subToken);        m_subToken        = 0; }
            if (m_deltaToken)      { m_events->Unsubscribe(m_deltaToken);      m_deltaToken      = 0; }
            if (m_listToken)       { m_events->Unsubscribe(m_listToken);       m_listToken       = 0; }
            if (m_toolCallToken)   { m_events->Unsubscribe(m_toolCallToken);   m_toolCallToken   = 0; }
            if (m_toolResultToken) { m_events->Unsubscribe(m_toolResultToken); m_toolResultToken = 0; }
            if (m_usageToken)      { m_events->Unsubscribe(m_usageToken);      m_usageToken      = 0; }
            if (m_approvalToken)   { m_events->Unsubscribe(m_approvalToken);   m_approvalToken   = 0; }
        }

        spdlog::info("[TRACE] WebSocketServer::Shutdown: stopping server");
        if (m_server) m_server->stop();

        // Разбудить все sender-потоки.
        spdlog::info("[TRACE] WebSocketServer::Shutdown: joining listener thread");
        {
            std::lock_guard lk(m_clientsMtx);
            for (auto& [_, c] : m_clients) {
                c->alive.store(false, std::memory_order_relaxed);
                c->cv.notify_all();
            }
        }

        if (m_thread.joinable()) m_thread.join();
        spdlog::info("[TRACE] WebSocketServer::Shutdown: listener thread joined");

        m_server.reset();
        m_events = nullptr;
        m_systems = nullptr;

        spdlog::info("[TRACE] WebSocketServer::Shutdown() exited");
    } catch (const std::exception& e) {
        spdlog::critical("[TRACE] WebSocketServer::Shutdown threw: {}", e.what());
        Core::Log::Flush();
    } catch (...) {
        spdlog::critical("[TRACE] WebSocketServer::Shutdown threw unknown exception");
        Core::Log::Flush();
    }
}

void WebSocketServer::RunClient(const std::string&  clientId,
                                const std::string&  remoteAddr,
                                httplib::ws::WebSocket& ws)
{
    try {
        spdlog::info("[TRACE] WebSocketServer::RunClient: client {} connected from {}", clientId, remoteAddr);

        auto client = std::make_shared<Client>();
        client->ws  = &ws;

        {
            std::lock_guard lk(m_clientsMtx);
            m_clients[clientId] = client;
        }

        // Чаты отправляем уже после регистрации клиента, иначе Enqueue не найдёт его
        // и список будет отброшен.
        SendChatList(clientId);
        spdlog::info("[TRACE] WebSocketServer::RunClient: client {} registered", clientId);

        // Приветственный status — попадёт в очередь и уйдёт, как только
        // sender-поток стартует.
        {
            nlohmann::json hello = {
                {"type", "status"},
                {"payload", {
                    {"state",    "ready"},
                    {"clientId", clientId}
                }}
            };
            std::lock_guard lk(client->mtx);
            client->outgoing.push(SafeDump(hello));
        }

        // --- Sender thread ---
        std::thread sender([client]() {
            while (client->alive.load(std::memory_order_relaxed)) {
                std::unique_lock lk(client->mtx);
                client->cv.wait(lk, [&] {
                    return !client->outgoing.empty()
                        || !client->alive.load(std::memory_order_relaxed);
                });

                while (!client->outgoing.empty()
                    && client->alive.load(std::memory_order_relaxed))
                {
                    std::string msg = std::move(client->outgoing.front());
                    client->outgoing.pop();
                    lk.unlock();
                    try {
                        client->ws->send(msg);
                    } catch (const std::exception& e) {
                        spdlog::warn("[WebSocketServer] send failed: {}", e.what());
                    }
                    lk.lock();
                }
            }
        });

        // --- Read loop (в этом же потоке) ---
        std::string msg;
        while (client->alive.load(std::memory_order_relaxed)) {
            auto res = ws.read(msg);
            if (res == httplib::ws::ReadResult::Fail) break;
            if (res == httplib::ws::ReadResult::Text) {
                OnClientMessage(clientId, msg);
            }
            // Binary игнорируем.
        }

        spdlog::info("[TRACE] WebSocketServer::RunClient: {} disconnected", clientId);
        std::string lastChatId;
        {
            std::lock_guard lk(m_clientsMtx);
            lastChatId = client->chatId;
        }
        SHam::Approval::ApprovalManager::Get().RequestStop(lastChatId);

        // --- Cleanup ---
        client->alive.store(false, std::memory_order_relaxed);
        client->cv.notify_all();
        if (sender.joinable()) sender.join();

        {
            std::lock_guard lk(m_clientsMtx);
            m_clients.erase(clientId);
        }

        spdlog::info("[TRACE] WebSocketServer::RunClient: client {} cleanup", clientId);
    } catch (const std::exception& e) {
        spdlog::critical("[TRACE] WebSocketServer::RunClient threw: {}", e.what());
        Core::Log::Flush();
    } catch (...) {
        spdlog::critical("[TRACE] WebSocketServer::RunClient threw unknown exception");
        Core::Log::Flush();
    }
}

void WebSocketServer::SendTo(const std::string& clientId, const std::string& text)
{
    Enqueue(clientId, text);
}

void WebSocketServer::Enqueue(const std::string& clientId, const std::string& text)
{
    // Снимок целей под локом карты, пуш — вне его.
    std::vector<std::shared_ptr<Client>> targets;
    {
        std::lock_guard lk(m_clientsMtx);
        if (clientId.empty()) {
            targets.reserve(m_clients.size());
            for (auto& [_, c] : m_clients) targets.push_back(c);
        } else {
            auto it = m_clients.find(clientId);
            if (it != m_clients.end()) targets.push_back(it->second);
        }
    }

    for (auto& c : targets) {
        bool pushed = false;
        {
            std::lock_guard lk(c->mtx);
            if (!c->alive.load(std::memory_order_relaxed)) continue;
            if (c->outgoing.size() >= kMaxOutgoing) {
                spdlog::warn("[WebSocketServer] outgoing overflow ({} msgs), dropping",
                             c->outgoing.size());
                continue;
            }
            c->outgoing.push(text);
            pushed = true;
        }
        if (pushed) c->cv.notify_one();
    }
}

void WebSocketServer::OnClientMessage(const std::string& clientId, const std::string& raw)
{
    try {
        auto j = nlohmann::json::parse(raw, nullptr, /*allow_exceptions=*/false);
        if (j.is_discarded()) {
            spdlog::warn("[WebSocketServer] {} bad JSON, ignored", clientId);
            return;
        }

        auto type    = j.value("type", std::string{});
        auto payload = j.value("payload", nlohmann::json::object());

        // payload_keys — ключи payload-а (не полный JSON).
        std::string payload_keys;
        for (auto it = payload.begin(); it != payload.end(); ++it) {
            if (it != payload.begin()) payload_keys += ", ";
            payload_keys += it.key();
        }
        spdlog::info("[TRACE] WebSocketServer::RunClient: {} received type='{}' payload_keys={}", clientId, type, payload_keys);

        if (type == "chat") {
            std::string chatId = payload.value("chatId", std::string{});
            std::string text   = payload.value("text", std::string{});

            // Разрешаем сообщение без текста, если пришёл хотя бы один кадр (только фото).
            bool hasImages = payload.contains("images") && payload["images"].is_array();
            if (chatId.empty() || (text.empty() && !hasImages)) return;

            // Запоминаем chatId клиента, чтобы при отключении отменять только его чат.
            std::lock_guard lk(m_clientsMtx);
            auto it = m_clients.find(clientId);
            if (it != m_clients.end()) {
                it->second->chatId = chatId;
            }

            Events::ChatMessage ev;
            ev.clientId = clientId;
            ev.chatId   = chatId;
            ev.text     = std::move(text);

            if (hasImages) {
                for (const auto& img : payload["images"]) {
                    if (img.is_string()) ev.images.push_back(img.get<std::string>());
                }
            }

            logChatImages(clientId, ev.chatId, ev.images);
            spdlog::trace("[WS::OnClientMessage] {} chat={} images={} ->", clientId, ev.chatId, ev.images.size());
            m_events->Emit(std::move(ev));
        } else if (type == "stop") {
            // Клиент просит остановить текущее выполнение агента. Передаём событие
            // на главный поток через EventBus — AgentSystem поставит atomic-флаг и
            // прервёт цикл инструментов внутри LlmClient.
            spdlog::trace("[WS::OnClientMessage] {} stop chat={} ->", clientId, payload.value("chatId", std::string{}));
            Events::ChatStop stop;
            stop.clientId = clientId;
            stop.chatId   = payload.value("chatId", std::string{});
            m_events->Emit(stop);
        } else if (type == "chat_load") {
            std::string chatId = payload.value("chatId", std::string{});
            if (!chatId.empty()) SendChatHistory(clientId, chatId);
        } else if (type == "tools") {
            // type == "tools" без action — GET-запрос: отправить список тулов.
            // type == "tools" с action enable/disable — переключить тулы через движок.
            const std::string action = payload.value("action", std::string{});
            if (action.empty()) {
                SendToolsList(clientId);
            } else if (action == "enable" || action == "disable") {
                HandleToolToggle(clientId, action, payload);
            }
        } else if (type == "tool_approval") {
            // HITL: пользователь принял решение по запросу на подтверждение опасного тула.
            // decision: "allow" — одобрить; "allow_session" — одобрить на весь чат;
            // "deny" — отклонить. Передаём решение ApprovalManager для разблокировки воркера.
            const std::string chatId = payload.value("chatId", std::string{});
            const std::string callId = payload.value("callId", std::string{});
            const std::string decision = payload.value("decision", std::string{});
            spdlog::info("[WS::OnClientMessage] {} tool_approval chat={} call={} -> {}",
                         clientId, chatId, callId, decision);
            SHam::Approval::ApprovalManager::Get().Decide(
                chatId, callId, decision == "allow", decision == "allow_session");
        } else if (type == "ping") {
            nlohmann::json pong = {{"type", "pong"}, {"payload", nlohmann::json::object()}};
            Enqueue(clientId, SafeDump(pong));
        } else {
            spdlog::debug("[WebSocketServer::OnClientMessage] {} unknown type '{}'", clientId, type);
        }
    } catch (const std::exception& e) {
        spdlog::warn("[WebSocketServer::OnClientMessage] {} bad message: {}", clientId, e.what());
    }
}

void WebSocketServer::OnChatDelta(const Events::ChatDelta& ev)
{
    // spdlog::info("[TRACE] WebSocketServer::OnChatDelta: entered");
    try {
        nlohmann::json j = {
            {"type", "assistant_delta"},
            {"payload", {
                {"chatId", ev.chatId},
                {"text",   ev.text},
                {"kind",   ev.kind == Events::DeltaKind::Reasoning ? "reasoning" : "content"}
            }}
        };
        Enqueue(ev.clientId, SafeDump(j));
    } catch (const std::exception& e) {
        spdlog::critical("[TRACE] WebSocketServer::OnChatDelta threw: {}", e.what());
        Core::Log::Flush();
    } catch (...) {
        spdlog::critical("[TRACE] WebSocketServer::OnChatDelta threw unknown exception");
        Core::Log::Flush();
    }
    // spdlog::info("[TRACE] WebSocketServer::OnChatDelta: exited");
}

void WebSocketServer::OnChatResponse(const Events::ChatResponse& ev)
{
    spdlog::info("[TRACE] WebSocketServer::OnChatResponse: entered");
    try {
        nlohmann::json j = {
            {"type", ev.isError ? "error" : "assistant"},
            {"payload", {
                {"chatId",    ev.chatId},
                {"text",      ev.text},
                {"reasoning", ev.reasoning}
            }}
        };
        Enqueue(ev.clientId, SafeDump(j));
    } catch (const std::exception& e) {
        spdlog::critical("[TRACE] WebSocketServer::OnChatResponse threw: {}", e.what());
        Core::Log::Flush();
    } catch (...) {
        spdlog::critical("[TRACE] WebSocketServer::OnChatResponse threw unknown exception");
        Core::Log::Flush();
    }
    spdlog::info("[TRACE] WebSocketServer::OnChatResponse: exited");
}

void WebSocketServer::SendChatList(const std::string& clientId)
{
    spdlog::info("[TRACE] WebSocketServer::SendChatList: entered");
    try {
        if (!m_systems) return;
        auto* store = m_systems->Get<ChatStore>();
        if (!store) return;

        nlohmann::json arr = nlohmann::json::array();
        for (auto& c : store->List()) {
            arr.push_back({
                {"id",            c.id},
                {"title",         c.title},
                {"updated_at",    c.updated_at},
                {"message_count", c.message_count}
            });
        }
        nlohmann::json j = {{"type", "chat_list"}, {"payload", {{"chats", arr}}}};
        Enqueue(clientId, SafeDump(j));
        spdlog::info("[TRACE] WebSocketServer::SendChatList: sent {} messages", arr.size());
    } catch (const std::exception& e) {
        spdlog::critical("[TRACE] WebSocketServer::SendChatList threw: {}", e.what());
        Core::Log::Flush();
    } catch (...) {
        spdlog::critical("[TRACE] WebSocketServer::SendChatList threw unknown exception");
        Core::Log::Flush();
    }
}

void WebSocketServer::SendChatHistory(const std::string& clientId, const std::string& chatId)
{
    spdlog::info("[TRACE] WebSocketServer::SendChatHistory: entered");
    try {
        if (!m_systems) return;
        auto* store = m_systems->Get<ChatStore>();
        if (!store) return;
        auto chat = store->Get(chatId);
        if (!chat) return;

    // Последние 50 сообщений — не тащим всю историю на диалог. Старые грузим
    // по мере прокрутки вверх через HTTP /api/chats/:id/messages?before=&limit=.
    constexpr std::size_t kRecentLimit = 50;
    auto msgs = store->GetRecentMessages(chatId, kRecentLimit);

    nlohmann::json msgsJson = nlohmann::json::array();
    for (const auto& m : msgs)
        msgsJson.push_back(MessageToJson(*m, "/uploads/"));

    // Стартовая оценка заполнения окна модели (локально, без HTTP): чтобы при открытии
    // чата или перезагрузке страницы полосочка Usage сразу показывала реальное
    // заполнение истории, а не серое «—». Точные цифры дойдут позже через SSE.
    SHam::Llm::TokenCount usage = chat->messages.empty() ? SHam::Llm::TokenCount{}
                                                         : m_llmEngine->EstimateUsage({}, chat->messages);
    int n_ctx = m_systems->GetConfig().Get<int>("llm.n_ctx", 262144);
    nlohmann::json uPayload = {
        {"chatId", chatId},
        {"n_ctx",   n_ctx},
        {"used",    usage.promptTokens},
        {"pct",     (n_ctx > 0) ? (usage.promptTokens * 100 / n_ctx) : 0},
        {"ok",      usage.ok}
    };
    nlohmann::json usageMsg = {{"type", "usage"}, {"payload", uPayload}};
    Enqueue(clientId, SafeDump(usageMsg));

    nlohmann::json j = {
        {"type", "chat_history"},
        {"payload", {{"chatId", chatId}, {"messages", msgsJson}}}
    };
    Enqueue(clientId, SafeDump(j));
    spdlog::info("[TRACE] WebSocketServer::SendChatHistory: sent {} messages", msgsJson.size());
} catch (const std::exception& e) {
    spdlog::critical("[TRACE] WebSocketServer::SendChatHistory threw: {}", e.what());
    Core::Log::Flush();
} catch (...) {
    spdlog::critical("[TRACE] WebSocketServer::SendChatHistory threw unknown exception");
    Core::Log::Flush();
}
}

void WebSocketServer::SendToolsList(const std::string& clientId)
{
    spdlog::info("[TRACE] WebSocketServer::SendToolsList: entered");
    try {
        if (!m_systems) return;
        auto* agent = m_systems->Get<SHam::Systems::AgentSystem>();
        if (!agent) return;
        auto* engine = agent->Engine();
        if (!engine) return;

        auto entries = engine->AllToolEntries();
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& e : entries) {
            arr.push_back({
                {"name",        e.name},
                {"description", e.description},
                {"enabled",     e.enabled},
                {"kind",        e.kind}
            });
        }
        nlohmann::json j = {{"type", "tools_list"}, {"payload", {{"tools", arr}}}};
        Enqueue(clientId, SafeDump(j));
        spdlog::info("[TRACE] WebSocketServer::SendToolsList: sent {} messages", arr.size());
    } catch (const std::exception& e) {
        spdlog::critical("[TRACE] WebSocketServer::SendToolsList threw: {}", e.what());
        Core::Log::Flush();
    } catch (...) {
        spdlog::critical("[TRACE] WebSocketServer::SendToolsList threw unknown exception");
        Core::Log::Flush();
    }
}

void WebSocketServer::HandleToolToggle(const std::string& clientId,
                                       const std::string& action,
                                       const nlohmann::json& payload)
{
    if (!m_systems) return;
    auto* agent = m_systems->Get<SHam::Systems::AgentSystem>();
    if (!agent) return;
    auto* engine = agent->Engine();
    if (!engine) return;

    auto names = payload.value("tools", nlohmann::json::array());
    if (!names.is_array()) {
        spdlog::warn("[WS::OnClientMessage] {} tools toggle: 'tools' must be an array", clientId);
        Enqueue(clientId, SafeDump(nlohmann::json{{"type", "tool_error"},
            {"payload", {{"success", false}, {"error", "invalid_params"}}}}));
        return;
    }

    std::vector<std::string> toolNames;
    toolNames.reserve(names.size());
    for (const auto& n : names) {
        if (n.is_string()) toolNames.push_back(n.get<std::string>());
    }

    nlohmann::json result;
    if (action == "enable") {
        auto enabled = engine->EnableTools(toolNames);
        // Сохраняем в конфиг секцию tools.default_enabled (только локальные тулы).
        // Если список ещё не зафиксирован — фиксируем текущий набор включённых локальных тулов.
        if (!m_systems->GetConfig().Has("tools.default_enabled")) {
            nlohmann::json def = nlohmann::json::array();
            for (const auto& e : engine->AllToolEntries()) {
                if (e.enabled && e.kind == "local") def.push_back(e.name);
            }
            m_systems->GetConfig().Set("tools.default_enabled", def);
            m_systems->GetConfig().Save();
        }
        result = nlohmann::json{{"type", "tool_result"},
            {"payload", {{"success", true}, {"action", "enable"}, {"tools", enabled}}}};
    } else { // action == "disable"
        auto disabled = engine->DisableTools(toolNames);
        // Обновляем список tools.default_enabled: пересчитываем все текущие включённые
        // локальные тулы (MCP-инструменты не храним в tools.default_enabled).
        nlohmann::json def = nlohmann::json::array();
        for (const auto& e : engine->AllToolEntries()) {
            if (e.enabled && e.kind == "local") def.push_back(e.name);
        }
        m_systems->GetConfig().Set("tools.default_enabled", def);
        m_systems->GetConfig().Save();
        result = nlohmann::json{{"type", "tool_result"},
            {"payload", {{"success", true}, {"action", "disable"}, {"tools", disabled}}}};
    }

    Enqueue(clientId, SafeDump(result));

    // Broadcast другим клиентам — аналогично chat_list. Передаём актуальное
    // состояние всех тулов после переключения.
    auto entries = engine->AllToolEntries();
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& e : entries) {
        arr.push_back({{"name", e.name}, {"description", e.description},
            {"enabled", e.enabled}, {"kind", e.kind}});
    }
    nlohmann::json j = {{"type", "tools_list"}, {"payload", {{"tools", arr}}}};
    Enqueue("", SafeDump(j));
}

void WebSocketServer::OnChatListChanged(const Events::ChatListChanged&)
{
    if (!m_systems) return;
    auto* store = m_systems->Get<ChatStore>();
    if (!store) return;

    nlohmann::json arr = nlohmann::json::array();
    for (auto& c : store->List()) {
        arr.push_back({
            {"id",            c.id},
            {"title",         c.title},
            {"updated_at",    c.updated_at},
            {"message_count", c.message_count}
        });
    }
    nlohmann::json j = {{"type", "chat_list"}, {"payload", {{"chats", arr}}}};
    Enqueue("", SafeDump(j));   // broadcast всем клиентам
}

} // namespace SHam::Systems