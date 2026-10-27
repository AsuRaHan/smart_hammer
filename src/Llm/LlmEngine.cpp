// ============================================================================
// LlmEngine.cpp — оркестратор нового LLM-слоя.
//
// Перенос из LlmClient::Chat (итерации tool-call'ов) + GetUsage/CountPromptTokens.
//
// Живёт ПАРАЛЛЕЛЬНО Systems::LlmClient: тот же публичный API, поэтому
// AgentSystem переключается одной строкой через llm.engine = "client" | "engine".
// ============================================================================

#include "Llm/LlmEngine.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Events/ChatEvents.h"
#include "Llm/ContextBudget.h"
#include "Llm/LlmBackend.h"
#include "Llm/LlmTypes.h"
#include "Llm/MessageAssembler.h"
#include "Llm/SseParser.h"
#include "Llm/ToolExecutor.h"
#include "Llm/ToolRegistry.h"
#include "Systems/ChatStore.h"

#include <cstddef>
#include <exception>
#include <string>
#include <utility>

namespace SHam::Llm {

// ---------------------------------------------------------------------------
// Конструктор
// ---------------------------------------------------------------------------

LlmEngine::LlmEngine(const EngineConfig&                    cfg,
                     std::unique_ptr<LlmBackend>             backend,
                     std::vector<std::shared_ptr<class ITool>>&& tools,
                     std::vector<std::unique_ptr<class McpClient>> mcpClients,
                     std::stop_token                         stop)
    : m_cfg(cfg),
      m_backend(std::move(backend)),
      m_registry(tools, std::move(mcpClients)),
      m_executor(m_registry,
                 [this](const std::string& callId, const std::string& name,
                        const std::string& arguments) {
                     if (m_onToolCall) {
                         Events::ChatToolCall ev;
                         ev.clientId = callId;
                         ev.chatId   = callId;
                         ev.callId   = callId;
                         ev.name     = name;
                         ev.arguments = arguments;
                         m_onToolCall(ev);
                     }
                 },
                 [this](const std::string& callId, const std::string& name,
                        const std::string& result) {
                     if (m_onToolResult) {
                         Events::ChatToolResult ev;
                         ev.clientId = callId;
                         ev.chatId   = callId;
                         ev.callId   = callId;
                         ev.name     = name;
                         ev.result   = result;
                         m_onToolResult(ev);
                     }
                 }) {
    spdlog::info("[LlmEngine] engine ready model='{}' backend='{}' n_ctx={} safety_margin={} recent_tool_results_full={}",
                 cfg.model, m_backend ? m_backend->Name() : "none", cfg.nCtx, cfg.safetyMargin,
                 cfg.recentToolResultsFull);
}

// ---------------------------------------------------------------------------
// Handlers / abort
// ---------------------------------------------------------------------------

void LlmEngine::SetHandlers(DeltaHandler      delta,
                            ToolCallHandler   toolCall,
                            ToolResultHandler toolResult)
{
    m_onDelta      = std::move(delta);
    m_onToolCall   = std::move(toolCall);
    m_onToolResult = std::move(toolResult);
}

bool LlmEngine::SetAbort(bool value) { return m_abort.exchange(value, std::memory_order_acq_rel); }

// ---------------------------------------------------------------------------
// Query API
// ---------------------------------------------------------------------------

std::vector<ToolSpec> LlmEngine::ToolSpecs() const { return m_registry.BuildSpecs(); }

std::size_t LlmEngine::McpServersCount() const { return m_registry.McpServersCount(); }

std::vector<std::string> LlmEngine::ServerIds() const { return m_registry.ServerIds(); }

// ---------------------------------------------------------------------------
// GetUsage — заполнение окна модели (Usage widget).
//
// Токены полного промпта (system + история + ввод) считаем через
// backend->CountTokens(request) → usage.prompt_tokens.
// ---------------------------------------------------------------------------

TokenCount LlmEngine::GetUsage(const Events::ChatMessage&       input,
                              const std::vector<StoredMessage>& history) const
{
    if (!m_backend) {
        TokenCount rc;
        rc.error = "no backend";
        return rc;
    }

    if (!m_cfg.enabled) return TokenCount{};

    Request request = BuildRequest(input, history);
    const TokenCount out = m_backend->CountTokens(request);
    out.ok = out.promptTokens > 0;
    return out;
}

// ---------------------------------------------------------------------------
// Chat — цикл итераций tool-call'ов.
// ---------------------------------------------------------------------------

LlmEngine::ThinkResult LlmEngine::Chat(const Events::ChatMessage&       input,
                                       const std::vector<StoredMessage>& history)
{
    spdlog::info("[LlmEngine] Chat start chatId='{}' clientId='{}' text_len={} images={} history={} model='{}'",
                 input.chatId, input.clientId, input.text.size(), input.images.size(),
                 history.size(), m_cfg.model);

    ThinkResult out;

    if (!m_cfg.enabled) {
        out.content = "Эхо от SHam: " + input.text;
        return out;
    }

    if (!m_backend) {
        out.isError = true;
        out.content = "Недоступен backend для модели";
        return out;
    }

    // Собрать request + messages одним проходом (budget уже посчитан).
    Request request = BuildRequest(input, history);

    std::string                 finalContent;
    std::string                 finalReasoning;
    std::vector<StoredToolStep> collected;
    m_abort = false;

    // FIX: сброс счётчиков повторов — РОВНО ОДИН РАЗ на весь turn, до цикла.
    m_toolCallRepeats.clear();

    try {
        for (int iter = 0; iter < m_cfg.maxToolIterations; ++iter) {

            if (iter > 0)
                spdlog::warn("[LlmEngine] iteration {} of {} started", iter, m_cfg.maxToolIterations);

            if (m_abort) {
                spdlog::info("[LlmEngine] aborted before iteration {} by user request", iter);
                out.isError = true;
                out.content = "Операция прервана пользователем на шаге " + std::to_string(iter);
                return out;
            }

            std::string buffer;
            std::string iterContent;
            std::string iterReasoning;
            SseParser parser;
            bool stopped = false;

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
                parser.Feed(buffer, emitDelta);
                return true;
            };

            std::string outError;
            const bool ok = m_backend->StreamChat(request, [&buffer](const Chunk& c) {
                buffer.append(c.text, c.text.size());
            }, outError);

            if (!ok) {
                spdlog::error("[LlmEngine] StreamChat error: {}", outError);
                out.isError = true;
                out.content = "Ошибка модели: " + outError;
                return out;
            }

            parser.Finish(emitDelta);
            finalContent   = iterContent;
            finalReasoning += iterReasoning;

            if (stopped) {
                spdlog::info("[LlmEngine] stopped before final answer; content={} bytes",
                             finalContent.size());
                out.content   = std::move(finalContent);
                out.reasoning = std::move(finalReasoning);
                out.tools     = std::move(collected);
                return out;
            }

            if (parser.ToolCalls().empty()) {
                spdlog::info("[LlmEngine] final answer; content={} bytes reasoning={} bytes",
                             finalContent.size(), finalReasoning.size());
                out.content   = std::move(finalContent);
                out.reasoning = std::move(finalReasoning);
                out.tools     = std::move(collected);
                return out;
            }

            if (!ExecuteToolCallsForIteration(input, parser.ToolCalls(), iterContent, collected, request.messages)) {
                spdlog::info("[LlmEngine] aborted during tool execution");
                out.content   = std::move(finalContent);
                out.reasoning = std::move(finalReasoning);
                out.tools     = std::move(collected);
                return out;
            }
        }

        spdlog::warn("[LlmEngine] exceeded {} tool iterations", m_cfg.maxToolIterations);
        out.isError = true;
        out.content = "Превышен лимит вызовов инструментов ("
                     + std::to_string(m_cfg.maxToolIterations) + " итераций)";
    } catch (const std::exception& e) {
        spdlog::error("[LlmEngine] Chat threw: {}", e.what());
        out.isError = true;
        out.content = std::string("Ошибка модели/тула: ") + e.what();
        out.reasoning.clear();
        return out;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Вспомогательные (приватные)
// ---------------------------------------------------------------------------

Request LlmEngine::BuildRequest(const Events::ChatMessage&       input,
                                const std::vector<StoredMessage>& history) const
{
    // Конвертировать StoredMessage → BudgetMessage.
    std::vector<BudgetMessage> budgetHistory;
    budgetHistory.reserve(history.size());
    for (const auto& m : history) {
        BudgetMessage bm;
        bm.role        = m.role;
        bm.content     = m.content;
        bm.reasoning   = m.reasoning;
        bm.toolCallId  = m.toolCallId;
        bm.attachments = m.attachments.empty() ? m.content : m.attachments[0];
        budgetHistory.push_back(std::move(bm));
    }

    const std::size_t schemaBytes = [&] {
        std::size_t bytes = 0;
        for (const auto& spec : m_registry.BuildSpecs()) {
            bytes += spec.name.size();
            bytes += spec.description.size();
            bytes += spec.parameters.dump().size();
        }
        return bytes;
    }();

    const BudgetParams params{static_cast<std::size_t>(m_cfg.nCtx),
                              static_cast<std::size_t>(m_cfg.maxTokens),
                              static_cast<std::size_t>(m_cfg.safetyMargin),
                              static_cast<std::size_t>(m_cfg.recentToolResultsFull),
                              static_cast<std::size_t>(m_cfg.systemPrompt.size()),
                              schemaBytes};

    const BudgetResult budget = ComputeBudget(budgetHistory, params);

    AssembleParams assembleParams{m_cfg.systemPrompt, m_cfg.vision, input.images};
    request.messages = AssembleMessages(budgetHistory, assembleParams, budget);
    request.tools    = m_registry.BuildSpecs();

    return request;
}

// ---------------------------------------------------------------------------
// ExecuteToolCallsForIteration — выполнить tool_call'ы одной итерации.
//
// Порт из LlmClient::ExecuteToolCallsForIteration:
//   • cap по 5 tool_calls на итерацию (kMaxToolsPerIteration);
//   • детект зацикливания по "name|arguments" (kMaxRepeats=3) — через m_toolCallRepeats;
//   • assistant(content, tool_calls) → messages;
//   • для каждого: ExecuteToolCall через m_executor, затем tool-ответ в messages;
//   • сохранение в ChatStore (текущая итерация).
// ---------------------------------------------------------------------------

bool LlmEngine::ExecuteToolCallsForIteration(const Events::ChatMessage&   input,
                                             const std::vector<ToolCallDelta>& acc,
                                             const std::string&           iterContent,
                                             std::vector<StoredToolStep>& collected,
                                             nlohmann::json&              messages)
{
    constexpr std::size_t kMaxToolsPerIteration = 5;
    constexpr int         kMaxRepeats           = 3;

    spdlog::info("[LlmEngine] parsed {} tool_call(s):", acc.size());
    for (const auto& [idx, a] : acc) {
        spdlog::info("[LlmEngine]   tc#{} name='{}' id='{}' args_len={} first128='{}'",
                     idx, a.name, a.id, a.arguments.size(), a.arguments.size() <= 128 ? a.arguments : a.arguments.substr(0, 128) + "...");
    }

    if (acc.size() > kMaxToolsPerIteration) {
        spdlog::warn("[LlmEngine] Model generated {} tool_calls in one iteration. Capping to {}.",
                     acc.size(), kMaxToolsPerIteration);
    }

    nlohmann::json tcArray = nlohmann::json::array();
    std::size_t keptCount = 0;
    for (const auto& [idx, a] : acc) {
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
    iterSteps.reserve(acc.size());

    std::size_t executed = 0;
    bool loopDetected = false;

    for (const auto& [idx, a] : acc) {
        if (m_abort) {
            spdlog::info("[LlmEngine] aborted during tool execution");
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
            spdlog::error("[LlmEngine] tool-loop detected: '{}' called {} times "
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

        spdlog::info("[LlmEngine] executing tool '{}' (id='{}', repeat={})",
                     a.name, a.id, repeatCnt);

        ToolStep step;
        std::string result = m_executor->Execute(input, a.id, a.name, a.arguments, step);
        spdlog::info("[LlmEngine] tool '{}' result={} bytes", a.name, result.size());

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
        spdlog::warn("[LlmEngine] breaking tool loop; turn will be terminated");
        return false;
    }

    return true;
}

std::string LlmEngine::Preview(const std::string& s, std::size_t n)
{
    return s.size() <= n ? s : s.substr(0, n) + "...";
}

} // namespace SHam::Llm
