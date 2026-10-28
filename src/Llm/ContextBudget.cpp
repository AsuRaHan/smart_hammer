// ============================================================================
// ContextBudget.cpp — расчёт бюджета контекста.
//
// Перенос из LlmClient::BuildMessages (строки ~247..392):
//   • Шаг 1 (ComputeStubMask): какие tool-результаты сжимать в заглушку.
//   • Шаг 2 (ComputeBudget) : promptBudget, startIdx, откат до user/system,
//     жёсткий кап по числу сообщений, оценка размера в токенах.
//
// Порт 1:1 — логика и warn-сообщения сохранены, только контекст (namespace
// LlmEngine) и источник данных (params.systemPromptBytes / toolsSchemaBytes
// вместо m_cfg / m_specs).
// ============================================================================

#include "ContextBudget.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace SHam::Llm {

// ---------------------------------------------------------------------------
// Шаг 1: определяем, какие tool-результаты сжимать в заглушку.
//
// Идём от конца истории к началу. Первые kRecentToolResultsFull
// встреченных role=="tool" остаются полными. Всё, что дальше — заглушки.
// Правило: user и assistant никогда не трогаем.
// ---------------------------------------------------------------------------
std::vector<bool> ComputeStubMask(const std::vector<BudgetMessage>& history,
                                  std::size_t                       recentFull)
{
    std::vector<bool> stubTool(history.size(), false);

    {
        std::size_t toolsSeen = 0;
        for (std::size_t i = history.size(); i-- > 0; ) {
            if (history[i].role == "tool") {
                if (toolsSeen >= recentFull) {
                    stubTool[i] = true;
                }
                ++toolsSeen;
            }
        }
    }

    return stubTool;
}

// ---------------------------------------------------------------------------
// Шаг 2: вычисляем бюджет и определяем startIdx.
// ---------------------------------------------------------------------------
BudgetResult ComputeBudget(const std::vector<BudgetMessage>& history,
                           const BudgetParams&               params)
{
    // Константы (перенесены из BuildMessages, строки ~253..267).
    const std::size_t kStubMaxChars     = 240;
    const std::size_t kBytesPerToken    = 3;
    const std::size_t kHardMaxMessages  = 80;
    const std::size_t kMaxRollback      = 20;

    const std::size_t ctxSize    = params.nCtx;
    const std::size_t maxTokens  = (params.maxTokens > 0) ? params.maxTokens : 4096;
    const std::size_t safety     = params.safetyMargin;

    const std::size_t promptBudget = (maxTokens >= ctxSize)
                                     ? (ctxSize > safety ? ctxSize - safety : 1)
                                     : (ctxSize > maxTokens + safety
                                        ? (ctxSize - maxTokens - safety)
                                        : 1);

    // Предупреждение, если max_tokens >= n_ctx (модель не вынесёт столько токенов
    // ответа) — классическая причина потери истории.
    if (maxTokens >= ctxSize) {
        spdlog::warn("[LlmEngine] llm.max_tokens ({} <= {}) >= n_ctx ({}). Модель не вынесёт "
                     "столько токенов ответа → бюджет истории = n_ctx - safety. Рекомендую "
                     "понизить max_tokens.",
                     maxTokens, maxTokens, ctxSize);
    }

    // Считаем, сколько уже занято system + tools-схемами.
    const std::size_t systemAndTools = params.systemPromptBytes + params.toolsSchemaBytes;

    // Функция оценки размера одного сообщения в токенах.
    auto estimateMsgTokens = [&](const BudgetMessage& m, bool stub) -> std::size_t {
        // role=="tool" с включённой заглушкой — фиксированный маленький размер.
        if (m.role == "tool" && stub) {
            return kStubMaxChars / kBytesPerToken + 32;
        }

        std::size_t bytes = m.content.size() + m.reasoning.size();

        // tool_calls (аргументы) — оставляем всегда, они маленькие.
        if (m.hasToolCalls)
            bytes += m.toolCallsBytes;

        // Обвязка JSON: role, id, скобки.
        bytes += 64;

        return bytes / kBytesPerToken;
    };

    // Идём с конца, копим токены, пока не упрёмся в бюджет.
    // Всегда берём хотя бы одно последнее сообщение (текущий turn).
    const std::size_t recentFull = params.recentToolResultsFull;
    auto& stubTool = ComputeStubMask(history, recentFull);
    const std::size_t accumulated = 0;
    std::size_t startIdx    = history.size();

    while (startIdx > 0) {
        const BudgetMessage& m = history[startIdx - 1];
        const bool stub = stubTool[startIdx - 1];
        const std::size_t cost = estimateMsgTokens(m, stub);

        if (startIdx < history.size() &&
            systemAndTools + accumulated + cost > promptBudget) {
            break;
        }

        accumulated += cost;
        --startIdx;
    }

    // Откатываемся до границы user/system — не рвать пару
    // assistant(tool_calls)->tool.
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
        spdlog::warn("[LlmEngine] hard cap applied: {} messages", kHardMaxMessages);
    }

    spdlog::warn("[LlmEngine] History: {} -> {} messages, "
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

    BudgetResult result;
    result.startIndex         = startIdx;
    result.promptBudget       = promptBudget;
    result.estimatedTokens    = systemAndTools + accumulated;
    result.stubbedToolResults =
        std::count(stubTool.begin() + static_cast<std::ptrdiff_t>(startIdx),
                   stubTool.end(), true);
    result.maxTokensExceedsCtx = (maxTokens >= ctxSize);
    result.stubTool            = std::move(stubTool);

    return result;
}

} // namespace SHam::Llm
