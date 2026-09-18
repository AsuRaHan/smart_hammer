#include "Systems/AgentSystem.h"
#include "Events/ChatEvents.h"
#include "Core/SystemManager.h"

#include "Core/Config.h"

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

    m_subToken = m_events->Subscribe<Events::ChatMessage>(
        [this](const Events::ChatMessage& ev) { OnChatMessage(ev); });

    // --- Worker ---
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
    // 1. Останавливаем worker — он может держать m_events.
    if (m_worker.joinable()) {
        m_worker.request_stop();
        m_tasksCv.notify_all();
        m_worker.join();
    }

    // 2. Теперь безопасно отписаться.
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

    // 1. Сохраняем сообщение пользователя и, если нужно, ставим заголовок.
    if (m_store) {
        m_store->AppendMessage(ev.chatId, "user", ev.text);
        m_store->AutoTitle(ev.chatId, ev.text);
    }

    // 2. Сигнал «начал» — пустой дельта, клиент создаст живой пузырь.
    if (m_events) {
        Events::ChatDelta start;
        start.clientId = ev.clientId;
        start.chatId   = ev.chatId;
        m_events->Emit(std::move(start));
    }

    // 3. Забираем историю.
    std::vector<StoredMessage> history;
    if (m_store) {
        if (auto c = m_store->Get(ev.chatId)) history = c->messages;
    }

    // 4. Запрос к LLM.
    bool isError = false;
    std::string reply;
    if (!m_llmEnabled) {
        reply = "Эхо от SHam: " + ev.text;
    } else {
        reply = ThinkStreaming(ev, history, isError);
    }

    // 5. Сохраняем ответ (только успешный).
    if (m_store && !isError && !reply.empty()) {
        m_store->AppendMessage(ev.chatId, "assistant", reply);
    }

    // 6. Финальное событие + обновление списка чатов.
    Events::ChatResponse resp;
    resp.clientId = ev.clientId;
    resp.chatId   = ev.chatId;
    resp.text     = std::move(reply);
    resp.isError  = isError;
    if (m_events) {
        m_events->Emit(std::move(resp));
        m_events->Emit(Events::ChatListChanged{});
    }
}

std::string AgentSystem::ThinkStreaming(const Events::ChatMessage& ev,
                                        const std::vector<StoredMessage>& history,
                                        bool& isError)
{
    isError = false;

    // ============================================================
    // 1. Разбираем base_url на scheme / host / port / pathPrefix
    // ============================================================
    std::string scheme = "http";
    std::string host;
    std::string pathPrefix;
    int         port = 80;

    std::string url = m_baseUrl;

    if (auto p = url.find("://"); p != std::string::npos) {
        scheme = url.substr(0, p);
        url    = url.substr(p + 3);
    }
    if (auto s = url.find('/'); s != std::string::npos) {
        pathPrefix = url.substr(s);       // например "/v1" или "/api"
        url        = url.substr(0, s);
    }
    if (auto c = url.find(':'); c != std::string::npos) {
        host = url.substr(0, c);
        try {
            port = std::stoi(url.substr(c + 1));
        } catch (...) {
            isError = true;
            return "Некорректный llm.base_url: '" + m_baseUrl + "'";
        }
    } else {
        host = url;
        port = (scheme == "https") ? 443 : 80;
    }

    if (host.empty()) {
        isError = true;
        return "Пустой host в llm.base_url: '" + m_baseUrl + "'";
    }

    // ============================================================
    // 2. HTTP-клиент и таймауты
    // ============================================================
    httplib::Client cli(scheme + "://" + host + ":" + std::to_string(port));
    cli.set_connection_timeout(10, 0);          // 10 сек на TCP-коннект
    cli.set_read_timeout(m_timeoutSec, 0);      // ответ модели — до m_timeoutSec
    cli.set_write_timeout(30, 0);
    cli.set_follow_location(true);

    // Для HTTPS: если OpenSSL не включён в сборке cpp-httplib,
    // запрос упадёт — предупредим об этом в логе.
    if (scheme == "https") {
        spdlog::debug("[AgentSystem] HTTPS scheme — требуется OpenSSL support в cpp-httplib");
    }

    // ============================================================
    // 3. Заголовки
    // ============================================================
    httplib::Headers headers;
    headers.emplace("Accept", "text/event-stream");
    if (!m_apiKey.empty()) {
        headers.emplace("Authorization", "Bearer " + m_apiKey);
    }

    // ============================================================
    // 4. Тело запроса: system + вся история диалога
    // ============================================================
    nlohmann::json messages = nlohmann::json::array();

    // 4.1. Системный промпт (если задан).
    if (!m_systemPrompt.empty()) {
        messages.push_back({
            {"role",    "system"},
            {"content", m_systemPrompt}
        });
    }

    // 4.2. История чата.
    //      history уже содержит и последнее сообщение пользователя —
    //      ChatStore::AppendMessage("user", ...) был вызван до нас в HandleTask.
    //      Поэтому вручную добавлять ev.text НЕ нужно.
    for (const auto& m : history) {
        // Защита от странных ролей (вдруг в файле что-то не то).
        if (m.role != "user" && m.role != "assistant" && m.role != "system") {
            continue;
        }
        messages.push_back({
            {"role",    m.role},
            {"content", m.content}
        });
    }

    // 4.3. Страховка: если по какой-то причине истории нет —
    //      хотя бы текущее сообщение не потеряем.
    if (messages.empty() ||
        (messages.size() == 1 && messages[0].value("role", "") == "system"))
    {
        messages.push_back({
            {"role",    "user"},
            {"content", ev.text}
        });
    }

    nlohmann::json body = {
        {"model",       m_model},
        {"messages",    messages},
        {"max_tokens",  m_maxTokens},
        {"temperature", m_temperature},
        {"stream",      true}
    };

    const std::string endpoint = pathPrefix + "/v1/chat/completions";
    spdlog::debug("[AgentSystem] POST {}{} model='{}' messages={} stream=true",
                  m_baseUrl, endpoint, m_model, messages.size());

    // ============================================================
    // 5. Буфер для парсинга SSE
    // ============================================================
    std::string buffer;      // накопитель сетевых чанков
    std::string fullText;    // всё, что собрали из дельт
    bool        aborted = false;

    auto emitDelta = [&](const std::string& chunk) {
        if (chunk.empty()) return;
        fullText += chunk;

        Events::ChatDelta d;
        d.clientId = ev.clientId;
        d.chatId   = ev.chatId;
        d.text     = chunk;
        if (m_events) m_events->Emit(std::move(d));
    };

    // ============================================================
    // 6. ContentReceiver — вызывается httplib на каждый сетевой чанк
    // ============================================================
    auto receiver = [&](const char* data, std::size_t len) -> bool {
        // Если основной поток просит остановки — прерываем стрим.
        if (m_worker.get_stop_token().stop_requested()) {
            aborted = true;
            return false;
        }

        buffer.append(data, len);

        // SSE-строки разделены \n, поля вида "data: {...}".
        std::size_t pos;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);

            // Отрезаем \r (Windows-серверы).
            if (!line.empty() && line.back() == '\r') line.pop_back();

            // Пустые строки — разделители событий, пропускаем.
            if (line.empty()) continue;

            // Нас интересуют только строки "data: ..."
            if (line.rfind("data:", 0) != 0) {
                // Прочие поля (event:, id:, retry:) — пока игнорируем.
                continue;
            }

            std::string payload = line.substr(5);
            if (!payload.empty() && payload.front() == ' ') payload.erase(0, 1);

            // Конец стрима.
            if (payload == "[DONE]") {
                return true;
            }

            try {
                auto j = nlohmann::json::parse(payload);

                if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty()) {
                    continue;
                }
                const auto& choice = j["choices"][0];

                // OpenAI-совместимый формат: choices[0].delta.content
                if (choice.contains("delta") && choice["delta"].is_object()) {
                    const auto& delta = choice["delta"];
                    if (delta.contains("content") && delta["content"].is_string()) {
                        std::string chunk = delta["content"].get<std::string>();
                        emitDelta(chunk);
                    }
                    // role:"assistant" в первом чанке — просто сигнал, пропускаем.
                }

                // Некоторые серверы дублируют финальный текст в finish_reason,
                // иногда с choices[0].message.content — не наш случай при stream=true.

            } catch (const std::exception& e) {
                // Не роняем стрим из-за одного плохого чанка.
                spdlog::debug("[AgentSystem] SSE chunk parse skip: {} | '{}'",
                              e.what(), payload.substr(0, 200));
            }
        }
        return true;
    };

    // ============================================================
    // 7. Отправка запроса
    // ============================================================
    auto res = cli.Post(endpoint, headers, body.dump(), "application/json", receiver);

    if (!res) {
        isError = true;
        const auto err = res.error();
        spdlog::error("[AgentSystem] LLM request failed: {} ({})",
                      httplib::to_string(err), static_cast<int>(err));
        return std::string("Не удалось связаться с моделью (")
             + httplib::to_string(err)
             + "). Проверьте llm.base_url и доступность сервера модели.";
    }

    if (res->status != 200) {
        isError = true;
        spdlog::error("[AgentSystem] LLM HTTP {}: {}", res->status, res->body);
        std::string body = res->body;
        if (body.size() > 500) body = body.substr(0, 500) + "…";
        return "Модель вернула HTTP " + std::to_string(res->status)
             + ": " + body;
    }

    // Прервано пользователем/шатдауном — не считаем это ошибкой.
    if (aborted) {
        spdlog::info("[AgentSystem] Streaming aborted by request");
        return fullText;
    }

    if (fullText.empty()) {
        spdlog::warn("[AgentSystem] Model returned empty stream");
        return "(модель не прислала ответа)";
    }

    spdlog::debug("[AgentSystem] Stream done. chars={}", fullText.size());
    return fullText;
}
} // namespace SHam::Systems