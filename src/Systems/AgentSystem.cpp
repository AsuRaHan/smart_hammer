#include "Systems/AgentSystem.h"
#include "Core/Config.h"
#include "Core/SystemManager.h"
#include "ApprovalManager.h"

#include <spdlog/spdlog.h>
#include <unordered_set>

// Локальные тулы — по одному классу на файл.
#include "Tools/GetTimeTool.h"
#include "Tools/ReadFileTool.h"
#include "Tools/WriteFileTool.h"
#include "Tools/ListDirTool.h"
#include "Tools/EditFileTool.h"
#include "Tools/DeleteFileTool.h"
#include "Tools/RunCommandTool.h"
#include "Tools/GitHubTool.h"
#include "Tools/WorkingDirectoryTool.h"
#include "Tools/WaitTool.h"
#include "Tools/FileGlobSearchTool.h"
#include "Tools/WebSearchTool.h"
#include "Tools/BrowseWebTool.h"
#include "Tools/GrepTool.h"
#include "Tools/RagTool.h"
#include "Systems/MemorySystem.h"
#include "Tools/MemoryTool.h"
#include "Tools/DelegateTaskTool.h"
#include "Tools/SshTool.h"
#include "Tools/RepoMapTool.h"

namespace SHam::Systems {

AgentSystem::~AgentSystem() { Shutdown(); }

// Авто-генерация id сервера из URL: host без схемы, порта и пути.
// http://localhost:5050/sse -> "localhost"
static std::string GenerateServerId(const std::string& url) {
    const char* scheme = "http";
    if (auto p = url.find("://"); p != std::string::npos) {
        const std::string rest = url.substr(p + 3);
        auto slash = rest.find('/');
        const std::string hostPort = slash == std::string::npos ? rest : rest.substr(0, slash);
        if (auto c = hostPort.find(':'); c != std::string::npos) return hostPort.substr(0, c);
        return hostPort;
    }
    auto slash = url.find('/');
    const std::string hostPort = slash == std::string::npos ? url : url.substr(0, slash);
    if (auto c = hostPort.find(':'); c != std::string::npos) return hostPort.substr(0, c);
    return hostPort;
}

    bool AgentSystem::Init(Core::SystemContext& ctx)
{
    m_events = &ctx.events;
    SHam::Approval::ApprovalManager::Get().SetConfig(&ctx.config);
    SHam::Approval::ApprovalManager::Get().SetNotifier(
        [this](const std::string& clientId, const std::string& chatId,
               const std::string& callId, const std::string& name, const std::string& args) {
            if (m_events) {
                m_events->Emit(Events::ChatToolApprovalRequest{clientId, chatId, callId, name, args});
            }
        });
    m_store  = ctx.systems.Get<ChatStore>();
    if (!m_store) {
        spdlog::error("[AgentSystem] ChatStore not found");
        return false;
    }
    // пока так. планируется создать менежера инструментов
    m_localTools = {
        std::make_shared<GetTimeTool>(),
        std::make_shared<ReadFileTool>(),
        std::make_shared<EditFileTool>(),
        std::make_shared<ListDirTool>(),
        std::make_shared<WriteFileTool>(),
        std::make_shared<DeleteFileTool>(),
        std::make_shared<RunCommandTool>(),
        std::make_shared<GitHubTool>(),
        // std::make_shared<WorkingDirectoryTool>(ctx.workingDirectory),
        std::make_shared<GrepTool>(),
        std::make_shared<FileGlobSearchTool>(),
        std::make_shared<WebSearchTool>(ctx.config.Get<std::string>("core.web_search_api_key", "")),
        std::make_shared<BrowseWebTool>()
    };

    // RAG-инструмент — только если RagSystem зарегистрирована (rag.enabled).
    // Вынесен из инициализатора: ternary с std::make_shared ломает
    // vector(initializer_list) на MSVC 14.44 (VS Build Tools 2022).
    // if (auto* rag = ctx.systems.Get<SHam::RagSystem>()) {
    //     m_localTools.push_back(std::make_shared<RagTool>(rag));
    // }

    // Долговременная память — только если MemorySystem зарегистрирована (memory.enabled).
    // LongTermMemory* передаём напрямую (как WebSearchTool — apiKey). nullptr — тул сам это обрабатывает.
    if (auto* memory = ctx.systems.Get<SHam::Systems::MemorySystem>()) {
        m_localTools.push_back(std::make_shared<MemoryTool>(memory->Get()));
    }

    // SSH-клиент на libssh2. Регистрация безусловная — проверка ssh.enabled
    // уже есть внутри SshTool::execute. tools.default_enabled управляет видимостью для LLM.
    m_localTools.push_back(std::make_shared<SshTool>(&ctx.config));

    // Репо-карта (tree-sitter): статический контекст о структуре проекта.
    // tools.default_enabled управляет видимостью для LLM.
    m_localTools.push_back(std::make_shared<RepoMapTool>(ctx.workingDirectory, &ctx.config));

    // --- Конфиг LLM (в единый struct) ---
    // Лямбда парсит строку base_url в разбитый Endpoint (scheme/host/port/pathPrefix).
    auto parse_url = [](const std::string& url, SHam::Llm::Endpoint& ep) {
        std::string u = url;
        if (auto p = u.find("://"); p != std::string::npos) {
            ep.scheme = u.substr(0, p);
            u = u.substr(p + 3);
        }
        if (auto s = u.find('/'); s != std::string::npos) {
            ep.pathPrefix = u.substr(s);
            u = u.substr(0, s);
        }
        if (auto c = u.find(':'); c != std::string::npos) {
            ep.host = u.substr(0, c);
            try { ep.port = std::stoi(u.substr(c + 1)); } catch (...) {}
        } else {
            ep.host = u;
            ep.port = (ep.scheme == "https") ? 443 : 80;
        }
    };
    m_llmConfig.enabled      = ctx.config.Get<bool>("llm.enabled", false);
    m_llmConfig.backend      = ctx.config.Get<std::string>("llm.backend", "openai");
    m_llmConfig.endpoint.authHeader = ctx.config.Get<std::string>("llm.auth_header", "Authorization");
    m_llmConfig.endpoint.authPrefix = ctx.config.Get<std::string>("llm.auth_prefix", "Bearer ");
    std::string baseUrl      = ctx.config.Get<std::string>("llm.base_url", "http://localhost:11434");
    parse_url(baseUrl, m_llmConfig.endpoint); // Парсим URL
    m_llmConfig.apiKey       = ctx.config.Get<std::string>("llm.api_key", "");
    m_llmConfig.endpoint.apiKey = m_llmConfig.apiKey;
    m_llmConfig.model        = ctx.config.Get<std::string>("llm.model", "llama3");
    m_llmConfig.systemPrompt = ctx.config.Get<std::string>("llm.system_prompt", "Ты — 'Smart Hammer' AI-ассистент.");
    m_llmConfig.timeoutSec   = ctx.config.Get<int>("llm.timeout_sec", 120);
    m_llmConfig.maxTokens    = ctx.config.Get<int>("llm.max_tokens", 8192);
    m_llmConfig.temperature  = ctx.config.Get<double>("llm.temperature", 0.7);
    m_llmConfig.topK         = ctx.config.Get<int>("llm.top_k", 40);
    m_llmConfig.topP         = ctx.config.Get<double>("llm.top_p", 0.95);
    m_llmConfig.minP         = ctx.config.Get<double>("llm.min_p", 0.05);
    m_llmConfig.repeatPenalty    = ctx.config.Get<double>("llm.repeat_penalty", 1.0);
    m_llmConfig.presencePenalty  = ctx.config.Get<double>("llm.presence_penalty", 0.0);
    m_llmConfig.frequencyPenalty = ctx.config.Get<double>("llm.frequency_penalty", 0.0);
    m_llmConfig.seed             = ctx.config.Get<int>("llm.seed", -1);
    m_llmConfig.repeatLastN      = ctx.config.Get<int>("llm.repeat_last_n", 64);
    m_llmConfig.recentToolResultsFull = ctx.config.Get<int>("llm.recent_tool_results_full", 6);
    m_llmConfig.maxToolIterations = ctx.config.Get<int>("llm.max_tool_iterations", 1000);
    m_llmConfig.loopDetectorEnabled = ctx.config.Get<bool>("llm.loop_detector_enabled", true);
    m_llmConfig.maxReasoningChars   = ctx.config.Get<int>("llm.max_reasoning_chars", 6000);
    m_llmConfig.vision           = ctx.config.Get<bool>("llm.vision", true);
    m_llmConfig.nCtx             = ctx.config.Get<int>("llm.n_ctx", 262144);
    m_llmConfig.safetyMargin     = ctx.config.Get<int>("llm.safety_margin", 4000);
    m_llmConfig.cachePrompt      = ctx.config.Get<bool>("llm.cache_prompt", true);
    m_llmConfig.idSlot           = ctx.config.Get<int>("llm.id_slot", -1);
    m_llmConfig.contextEconomy   = ctx.config.Get<bool>("llm.context_economy", true);
    // --- Локальные тулы (по одному классу на файл).
    //      member (а не локальный вектор в теле Init): на MSVC 14.44 локальное
    //      "std::vector<std::unique_ptr<ITool>>" ломает сборку через сломанный
    //      vector(initializer_list) — компилируется только путь operator=.

    // --- MCP (если включён в конфиге). Поддержка нескольких серверов.
    const bool mcpEnabled = ctx.config.Get<bool>("mcp.enabled", false);
    if (mcpEnabled) {
        std::vector<std::unique_ptr<McpClient>> clients;

        // Прямой доступ к дереву: Get<T> по значению, а массивы могут отсутствовать.
        const nlohmann::json& mcpNode = ctx.config.Raw().at("mcp");
        // Читаем «сырой» узел servers как json (а не vector<string>, иначе объекты
        // из дефолтного конфига ломают vector<string>). nullptr, если ключа нет.
        nlohmann::json serversRaw = mcpNode.value("servers", nlohmann::json::array());

        // Нормализуем список: принимаем и строки-URL, и объекты {url, id}.
        // Иначе дефолтный конфиг (массив объектов) ломает сборку vector<string>.
        std::vector<std::string> servers;
        for (const auto& s : serversRaw) {
            if (s.is_string()) {
                servers.emplace_back(s.get<std::string>());
            } else if (s.contains("url")) {
                servers.emplace_back(s.at("url").get<std::string>());
            }
        }

        if (servers.empty()) {
            spdlog::warn("[AgentSystem] 'mcp.servers' пуст/некорректен — берём дефолтный URL");
            servers = std::vector<std::string>{"http://localhost:5050/sse"};
        }

        // id для каждого сервера: авто-сгенерированный из URL (host без порта/пути).
        // При коллизиях — уникальный суффикс индекса.
        std::vector<std::string> ids;
        {
            std::unordered_set<std::string> seenIds;
            for (const auto& url : servers) {
                if (seenIds.insert(GenerateServerId(url)).second == false) {
                    ids.emplace_back("s" + std::to_string(clients.size())); // уникальн. суффикс
                } else {
                    ids.push_back(*seenIds.find(GenerateServerId(url)));
                }
            }
        }

        for (size_t i = 0; i < servers.size(); ++i) {
            const std::string sseUrl = servers[i];
            auto client = std::make_unique<McpClient>();
            client->SetServerId(ids[i]);
            if (client->Connect(sseUrl, ids[i])) {
                spdlog::info("[AgentSystem] MCP server '{}' connected: {} tools", ids[i], client->GetTools().size());
                clients.push_back(std::move(client));
            } else {
                spdlog::warn("[AgentSystem] MCP server '{}' failed to connect; continuing without it", ids[i]);
            }
        }

        if (clients.empty()) {
            m_mcpClients.clear();
            spdlog::warn("[AgentSystem] No MCP servers available");
        } else if (clients.size() == 1) {
            m_mcpClients = std::move(clients);       // сохраним вектор для единой схемы ниже
        } else {
            for (auto& c : clients) m_mcpClients.push_back(std::move(c));
        }

        // Лог сводки — сколько серверов/тулов передано в LlmClient.
        spdlog::info("[AgentSystem] MCP: {} server(s), total tools aggregated", m_mcpClients.size());
    }

    // --- Движок чат-модели (создание через фабрику) ---
    std::stop_token token = m_stopSource.get_token();
    // Перекладываем тулы в движок (движение). После этого m_localTools пуст.
    // Копируем уже собранные локальные инструменты (shared_ptr) для передачи в субагент.
    // Внутри DelegateTaskTool сам себя отфильтрует, чтобы не было рекурсии.
    auto toolsForSubAgent = m_localTools;
    m_localTools.push_back(std::make_shared<DelegateTaskTool>(
        m_llmConfig, std::move(toolsForSubAgent), m_events, token,
        [this]() -> std::pair<std::string, std::string> {
            std::lock_guard lock(m_activeMtx);
            return {m_activeClientId, m_activeChatId};
        }));

    auto requireApproval = ctx.config.Get<std::vector<std::string>>(
        "tools.require_approval", std::vector<std::string>{"run_command", "ssh", "delete_file"});
    m_llmClient = SHam::Llm::LlmEngineFactory::Create(m_llmConfig, std::move(m_localTools),
                                                       std::move(m_mcpClients), token, requireApproval);

    // Применяем политику инструментов из config.json: забаненные (tools.disabled)
    // не регистрируем в движке, а tools.default_enabled задаёт стартовый набор.
    if (ctx.config.Has("tools.default_enabled")) {
        auto defEnabled = ctx.config.Get<std::vector<std::string>>("tools.default_enabled", {});
        m_llmClient->SetDefaultEnabled(defEnabled);
    }
    if (ctx.config.Has("tools.disabled")) {
        auto disabled = ctx.config.Get<std::vector<std::string>>("tools.disabled", {});
        if (!disabled.empty()) {
            m_llmClient->DisableTools(disabled);
        }
    }

    // LlmClient читает bytes картинок из истории (path -> data-URL) через ChatStore.
    m_llmClient->SetStore(m_store);

    // UI-события: клиент publishes их в EventBus (они прийдут с воркера).
    m_llmClient->SetHandlers(
        [this](const Events::ChatDelta& d) { if (m_events) m_events->Emit(d); },
        [this](const Events::ChatToolCall& c) { if (m_events) m_events->Emit(c); },
        [this](const Events::ChatToolResult& r) { if (m_events) m_events->Emit(r); });

    // Мгновенное обновление Usage-виджета прямо во время SSE-стрима (0 мс задержки):
    // реальный prompt_tokens/completion_tokens от LLM-сервера доходит в каждом чанке.
    m_llmClient->SetUsageHandler(
        [this](const Events::ChatUsage& u) { if (m_events) m_events->Emit(u); });

    // --- Подписка на сообщения + воркер ---
    m_subToken = m_events->Subscribe<Events::ChatMessage>(
        [this](const Events::ChatMessage& ev) { OnChatMessage(ev); });

    // Подписка на "Стоп" из UI. Хендлер выполняется на основном потоке: ставит atomic-флаг,
    // который воркер проверяет в LlmClient между шагами tool-loop. Сам агент НЕ выходит —
    // после обработки текущей задачи продолжает ловить новые сообщения.
    m_stopToken = m_events->Subscribe<Events::ChatStop>([this](const Events::ChatStop& ev) { OnChatStop(ev); });

    // jthread берёт stop_source в первый параметр, но нам нужен тот же сигнал
    // m_stopSource, что и для LlmClient. Поэтому передаём ему лямбду без
    // stop_token — он сам создаст внутренний токен и сразу собьётся в
    // m_stopSource.get_token(). А Shutdown дёргает один m_stopSource на обоих.
    m_worker = std::jthread([this] { WorkerLoop(m_stopSource.get_token()); });

    if (m_llmConfig.enabled) {
        spdlog::info("[AgentSystem] LLM enabled: model='{}' scheme='{}' host='{}' port={} (streaming)",
                     m_llmConfig.model, m_llmConfig.endpoint.scheme, m_llmConfig.endpoint.host, m_llmConfig.endpoint.port);
    } else {
        spdlog::warn("[AgentSystem] LLM disabled in config — using echo mode");
    }
    spdlog::info("[AgentSystem] Ready");
    return true;
}

void AgentSystem::Shutdown()
{
    if (m_worker.joinable()) {
        m_stopSource.request_stop();   // стоп воркеру + LlmClient одним махом
        m_tasksCv.notify_all();
        m_worker.join();
    }
    if (m_events) {
        if (m_subToken)      { m_events->Unsubscribe(m_subToken);     m_subToken      = 0; }
        if (m_stopToken)     { m_events->Unsubscribe(m_stopToken);    m_stopToken     = 0; }
    }
    m_events = nullptr;
}

void AgentSystem::OnChatStop(const Events::ChatStop& ev)
{
    // Кнопка «Стоп» нажата. Сравниваем с активным чатом (защита m_activeMtx):
    // прерываем только ту генерацию, что идёт в этом же чате.
    std::lock_guard stdLock(m_activeMtx);
    const std::string activeChatId = m_activeChatId;
    if (activeChatId.empty() || (!ev.chatId.empty() && ev.chatId != activeChatId)) {
        spdlog::info("[AgentSystem] ChatStop client={} chat={} -> не свой чат (active={}), игнорирую",
                     ev.clientId, ev.chatId, activeChatId);
        return;
    }
    spdlog::info("[AgentSystem] ChatStop client={} chat={} -> прерываю текущую задачу", ev.clientId, ev.chatId);
    SHam::Approval::ApprovalManager::Get().RequestStop(ev.chatId);
    // Передаём флаг в движок через public API — строка SetAbort там читает именно его.
    if (m_llmClient) m_llmClient->SetAbort(true);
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

// RAII-хранитель активного чата: забирает мьютекс при входе и очищает ID при выходе
// (срабатывает даже при исключении). Гарантирует, что active-IDs не «зависают»
// после завершения задачи.
struct ActiveChatGuard {
    ActiveChatGuard(std::mutex& mtx, std::string& activeClient, std::string& activeChat,
                    const std::string& newClient, const std::string& newChat)
        : m_mtx(mtx), m_clientId(activeClient), m_chatId(activeChat) {
        std::lock_guard<std::mutex> lock(m_mtx);
        m_clientId = newClient;
        m_chatId   = newChat;
    }
    ~ActiveChatGuard() {
        std::lock_guard<std::mutex> lock(m_mtx);
        m_clientId.clear();
        m_chatId.clear();
    }
    ActiveChatGuard(const ActiveChatGuard&) = delete;
    ActiveChatGuard& operator=(const ActiveChatGuard&) = delete;

    std::mutex&  m_mtx;
    std::string& m_clientId;
    std::string& m_chatId;
};

void AgentSystem::HandleTask(const Events::ChatMessage& ev)
{
    // Обёртка ловит ЛЮБОЕ исключение (из BuildRequest, из m_store, из LlmClient и т.п.),
    // чтобы воркер-потоковый цикл не умер. Всё, что уже сохранено на диске до падения, остаётся.
    try {
        // Захватываем активные ID (предыдущего задания) под локом, затем уже перезаписываем
        // ими текущие. Обёртка гарантирует, что кнопка «Стоп», пришедшая в момент замены,
        // не прочтёт «полупереходное» состояние, и active-IDs не «зависают» после задачи.
        ActiveChatGuard activeGuard(m_activeMtx, m_activeClientId, m_activeChatId, ev.clientId, ev.chatId);
        spdlog::trace("[AgentSystem] <- client={} chat={} text='{}'", ev.clientId, ev.chatId, ev.text);

        // Сбрасываем флаг отмены в самом начале задачи (до стартовой ChatDelta и до GetUsage),
        // чтобы «Стоп», нажатый в первые секунды, гарантированно прервал именно эту генерацию.
        if (m_llmClient) m_llmClient->SetAbort(false);

    // Картинки из UI: сохраняем bytes на диск, путь кладем в сообщение. Текстовый
    // тёрн без картинок идёт как раньше (attachments = {} по умолчанию).
    std::vector<std::string> attachments;
    for (const auto& dataUrl : ev.images) {
        std::string rel = m_store->SaveAttachment(ev.chatId, dataUrl);
        if (!rel.empty()) {
            spdlog::trace("[AgentSystem] saved image {} bytes (data-URL {} bytes) -> '{}' (rel={})",
                          dataUrl.size(), rel.size(), rel, rel);
            attachments.push_back(rel);
        } else {
            spdlog::warn("[AgentSystem] failed to save image: data-URL was {} bytes", dataUrl.size());
        }
    }
    m_store->AppendMessage(ev.chatId, "user", ev.text, attachments);
    m_store->AutoTitle(ev.chatId, ev.text);

    // Сигнал «начал» — пустой delta, клиент создаст живой пузырь.
    if (m_events) {
        Events::ChatDelta start;
        start.clientId = ev.clientId;
        start.chatId   = ev.chatId;
        m_events->Emit(std::move(start));
    }

    std::vector<StoredMessage> history;
    if (auto c = m_store->Get(ev.chatId)) history = c->messages;

    // Диагностика роста контекста между ходами (один лог на новый ход пользователя):
    // показывает, как разрастается история — главный индикатор переполнения окна модели.
    // Плюс токены промпта относительно n_ctx (Usage widget, аналог KV-cache occupancy в llama.cpp).
    // Стартовую оценку вычисляем локально (без HTTP) и сразу отправляем в UI — чтобы
    // полосочка заполнения появилась мгновенно при отправке сообщения. Точные цифры
    // (prompt_tokens/completion_tokens от LLM-сервера) дойдут через ChunkKind::Usage
    // в потоке стрима и обновят виджет на каждой итерации вызова инструментов.
    {
        std::size_t histBytes = 0;
        for (const auto& m : history) {
            histBytes += static_cast<std::size_t>(m.content.size()) + m.reasoning.size();
        }
        spdlog::info("[AgentSystem] diag newTurn chatId={} textLen={} messagesBeforeChat={} approxHistBytes={}",
                     ev.chatId, ev.text.size(), history.size(), histBytes);

        TokenCount usage = (m_llmClient)
            ? m_llmClient->EstimateUsage(ev, history)
            : TokenCount{};

        std::string status = usage.ok ? "ok" : "nctx=0";
        spdlog::info("[AgentSystem] diag usage chatId={} model={} n_ctx={} used={} pct={} bytes={} [{}]",
                     ev.chatId, m_llmConfig.model, usage.n_ctx, usage.used, usage.pct, histBytes, status);

        if (m_events) {
            Events::ChatUsage u;
            u.clientId  = ev.clientId;
            u.chatId    = ev.chatId;
            u.n_ctx     = usage.n_ctx;
            u.used      = usage.used;
            u.pct       = usage.pct;
            u.ok        = usage.ok;
            m_events->Emit(std::move(u));
        }
    }
    SHam::Llm::LlmEngine::ThinkResult result;
    if (m_llmClient && !m_llmClient->IsAborted()) result = m_llmClient->Chat(ev, history);
    else {
        result.isError = true;
        result.content = "Прервано пользователем";
    }

    if (!result.isError && !result.content.empty()) {
        m_store->AppendAssistantMessage(ev.chatId, result.content, result.reasoning, result.tools);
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

    }catch (const std::exception& e) {
        // ЛОВИМ ЛЮБОЕ ИСКЛЮЧЕНИЕ, чтобы не убить воркер
        spdlog::critical("[AgentSystem] CRITICAL ERROR in HandleTask: {}", e.what());

        Events::ChatResponse resp;
        resp.clientId  = ev.clientId;
        resp.chatId    = ev.chatId;
        resp.text      = "Внутренняя ошибка агента: " + std::string(e.what());
        resp.isError   = true;
        if (m_events) m_events->Emit(std::move(resp));
    }

}

} // namespace SHam::Systems
