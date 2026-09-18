#include "Systems/AgentSystem.h"
#include "Events/ChatEvents.h"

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
    spdlog::info("[AgentSystem] <- client={} text='{}'", ev.clientId, ev.text);

    // Сигнал «начал» — пустой delta, чтобы клиент создал живой пузырь.
    if (m_events) {
        Events::ChatDelta start;
        start.clientId = ev.clientId;
        m_events->Emit(std::move(start));
    }

    bool isError = false;
    std::string reply;

    if (!m_llmEnabled) {
        reply = "Эхо от SHam: " + ev.text;
    } else {
        reply = ThinkStreaming(ev, isError);
    }

    Events::ChatResponse resp;
    resp.clientId = ev.clientId;
    resp.text     = std::move(reply);
    resp.isError  = isError;
    if (m_events) m_events->Emit(std::move(resp));
}

std::string AgentSystem::ThinkStreaming(const Events::ChatMessage& ev, bool& isError)
{
    isError = false;

    // --- Парсим base_url ---
    std::string scheme = "http";
    std::string host;
    int port = 80;
    std::string url = m_baseUrl;
    std::string pathPrefix;

    if (auto p = url.find("://"); p != std::string::npos) {
        scheme = url.substr(0, p);
        url    = url.substr(p + 3);
    }
    if (auto s = url.find('/'); s != std::string::npos) {
        pathPrefix = url.substr(s);
        url        = url.substr(0, s);
    }
    if (auto c = url.find(':'); c != std::string::npos) {
        host = url.substr(0, c);
        port = std::stoi(url.substr(c + 1));
    } else {
        host = url;
        port = (scheme == "https") ? 443 : 80;
    }

    httplib::Client cli(scheme + "://" + host + ":" + std::to_string(port));
    cli.set_connection_timeout(10, 0);
    cli.set_read_timeout(m_timeoutSec, 0);
    cli.set_write_timeout(30, 0);

    httplib::Headers headers = {
        {"Accept", "text/event-stream"}
    };
    if (!m_apiKey.empty()) headers.emplace("Authorization", "Bearer " + m_apiKey);

    nlohmann::json body = {
        {"model", m_model},
        {"messages", nlohmann::json::array({
            {{"role", "system"}, {"content", m_systemPrompt}},
            {{"role", "user"},   {"content", ev.text}}
        })},
        {"max_tokens",  m_maxTokens},
        {"temperature", m_temperature},
        {"stream",      true}
    };

    const std::string endpoint = pathPrefix + "/v1/chat/completions";
    spdlog::debug("[AgentSystem] POST {}{} model={} stream=true",
                  m_baseUrl, endpoint, m_model);

    std::string buffer;
    std::string fullText;

    // Копим полный текст, чтобы вернуть его как финальный (на случай,
    // если клиент отвалился и не получил часть дельт).
    auto emitDelta = [&](const std::string& chunk) {
        fullText += chunk;
        Events::ChatDelta d;
        d.clientId = ev.clientId;
        d.text     = chunk;
        if (m_events) m_events->Emit(std::move(d));
    };

    auto receiver = [&](const char* data, std::size_t len) {
        // Парсим SSE-поток.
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
                if (j.contains("choices") && !j["choices"].empty()) {
                    auto& choice = j["choices"][0];
                    if (choice.contains("delta") && choice["delta"].contains("content")) {
                        std::string chunk = choice["delta"]["content"].get<std::string>();
                        if (!chunk.empty()) emitDelta(chunk);
                    }
                }
            } catch (const std::exception& e) {
                spdlog::debug("[AgentSystem] SSE parse skip: {}", e.what());
            }
        }
        return true;
    };

    auto res = cli.Post(endpoint, headers, body.dump(), "application/json", receiver);

    if (!res) {
        isError = true;
        spdlog::error("[AgentSystem] LLM request failed: {}",
                      httplib::to_string(res.error()));
        return "Не удалось связаться с моделью. Проверьте llm.base_url в config.json.";
    }

    if (res->status != 200) {
        isError = true;
        spdlog::error("[AgentSystem] LLM HTTP {}: {}", res->status, res->body);
        return "Модель вернула ошибку " + std::to_string(res->status) + ". " + res->body;
    }

    // Если по какой-то причине текст не пришёл (пустой ответ) — сообщим.
    if (fullText.empty()) {
        return "(модель не прислала ответа)";
    }
    // В режиме стриминга возвращаем ПОЛНЫЙ текст — клиент может использовать
    // его как fallback, если что-то пропустил.
    return fullText;
}

} // namespace SHam::Systems