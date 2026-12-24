#include "Llm/ContextBudget.h"
#include <spdlog/spdlog.h>
#include <algorithm>

namespace SHam::Llm {

std::vector<bool> ComputeStubMask(const std::vector<BudgetMessage>& history, std::size_t recentFull) {
    std::vector<bool> stubTool(history.size(), false);
    std::size_t toolsSeen = 0;
    // Идём с конца к началу: последние `recentFull` tool-результатов держим
    // целиком, а более старые сжимаем в заглушки.
    for (std::size_t i = history.size(); i-- > 0; )
    {
        if (history[i].role == "tool")
        {
            if (toolsSeen < recentFull)
                ++toolsSeen;
            else
                stubTool[i] = true;
        }
    }
    return stubTool;
}

BudgetResult ComputeBudget(const std::vector<BudgetMessage>& history, const BudgetParams& params) {
    const std::size_t ctxSize    = params.nCtx;
    const std::size_t maxTokens  = (params.maxTokens > 0) ? params.maxTokens : 4096;
    const std::size_t safety     = params.safetyMargin;

    const std::size_t promptBudget = (maxTokens >= ctxSize)
                                     ? (ctxSize > safety ? ctxSize - safety : 1)
                                     : (ctxSize > maxTokens + safety ? (ctxSize - maxTokens - safety) : 1);

    const std::size_t systemAndTools = params.systemPromptBytes + params.toolsSchemaBytes;

    // Расчёт объёма всей истории БЕЗ сжатия (старые tool-результаты считаем целиком).
    std::size_t rawHistoryTokens = 0;
    auto estimateMsgTokens = [&](const BudgetMessage& m, bool stub) -> std::size_t {
        if (m.role == "tool" && stub) return params.kStubMaxChars / params.kBytesPerToken + 32;
        std::size_t bytes = m.content.size();
        if (m.hasToolCalls) bytes += m.toolCallsBytes;
        bytes += 64;
        return bytes / params.kBytesPerToken;
    };
    for (const auto& m : history) rawHistoryTokens += estimateMsgTokens(m, false);

    // --- Умный порог экономайзера ---
    // Если экономайзер выключен — старые tool-результаты не сжимаем вообще,
    // чтобы префикс промпта для KV-кэша оставался 100% неизменным.
    std::vector<bool> stubTool(history.size(), false);
    if (params.contextEconomy) {
        const std::size_t totalWithoutStub = systemAndTools + rawHistoryTokens;
        // Если общий объём меньше 75% от promptBudget — не сжимаем, чтобы сохранить
        // 100% совпадение префикса для KV-кэша llama-server между ходами.
        if (totalWithoutStub >= (promptBudget * 75 / 100)) {
            stubTool = ComputeStubMask(history, params.recentToolResultsFull);
        }
    }
    std::size_t stubbedToolResults = 0;
    for (const bool stub : stubTool) stubbedToolResults += stub;
    std::size_t accumulated = 0;
    std::size_t startIdx    = history.size();

    while (startIdx > 0) {
        const BudgetMessage& m = history[startIdx - 1];
        const std::size_t cost = estimateMsgTokens(m, stubTool[startIdx - 1]);
        if (startIdx < history.size() && systemAndTools + accumulated + cost > promptBudget) break;
        accumulated += cost;
        --startIdx;
    }

    std::size_t rolled = 0;
    // ИСПРАВЛЕНИЕ: добавлено startIdx < history.size() для защиты от вылета за границы
    while (startIdx > 0 && startIdx < history.size() &&
           history[startIdx].role != "user" && history[startIdx].role != "system"
           && rolled < params.kMaxRollback) {
        --startIdx;
        ++rolled;
    }

    if (history.size() - startIdx > params.kHardMaxMessages) {
        startIdx = history.size() - params.kHardMaxMessages;
    }

    BudgetResult result;
    result.startIndex = startIdx;
    result.promptBudget = promptBudget;
    result.estimatedTokens = systemAndTools + accumulated;
    result.maxTokensExceedsCtx = (maxTokens >= ctxSize);
    result.stubbedToolResults = stubbedToolResults;
    result.stubTool = std::move(stubTool);
    return result;
}

} // namespace SHam::Llm
