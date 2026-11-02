#include "Llm/ContextBudget.h"
#include <spdlog/spdlog.h>
#include <algorithm>

namespace SHam::Llm {

std::vector<bool> ComputeStubMask(const std::vector<BudgetMessage>& history, std::size_t recentFull) {
    std::vector<bool> stubTool(history.size(), false);
    std::size_t toolsSeen = 0;
    for (std::size_t i = history.size(); i-- > 0; ) {
        if (history[i].role == "tool") {
            if (toolsSeen >= recentFull) stubTool[i] = true;
            ++toolsSeen;
        }
    }
    return stubTool;
}

BudgetResult ComputeBudget(const std::vector<BudgetMessage>& history, const BudgetParams& params) {
    const std::size_t kStubMaxChars     = 240;
    const std::size_t kBytesPerToken    = 3;
    const std::size_t kHardMaxMessages  = 80;
    const std::size_t kMaxRollback      = 20;

    const std::size_t ctxSize    = params.nCtx;
    const std::size_t maxTokens  = (params.maxTokens > 0) ? params.maxTokens : 4096;
    const std::size_t safety     = params.safetyMargin;

    const std::size_t promptBudget = (maxTokens >= ctxSize)
                                     ? (ctxSize > safety ? ctxSize - safety : 1)
                                     : (ctxSize > maxTokens + safety ? (ctxSize - maxTokens - safety) : 1);

    const std::size_t systemAndTools = params.systemPromptBytes + params.toolsSchemaBytes;

    auto estimateMsgTokens = [&](const BudgetMessage& m, bool stub) -> std::size_t {
        if (m.role == "tool" && stub) return kStubMaxChars / kBytesPerToken + 32;
        std::size_t bytes = m.content.size() + m.reasoning.size();
        if (m.hasToolCalls) bytes += m.toolCallsBytes;
        bytes += 64;
        return bytes / kBytesPerToken;
    };

    auto stubTool = ComputeStubMask(history, params.recentToolResultsFull);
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
           history[startIdx].role != "user" && history[startIdx].role != "system" &&
           rolled < kMaxRollback) {
        --startIdx;
        ++rolled;
    }

    if (history.size() - startIdx > kHardMaxMessages) {
        startIdx = history.size() - kHardMaxMessages;
    }

    BudgetResult result;
    result.startIndex = startIdx;
    result.promptBudget = promptBudget;
    result.estimatedTokens = systemAndTools + accumulated;
    result.maxTokensExceedsCtx = (maxTokens >= ctxSize);
    result.stubTool = std::move(stubTool);
    return result;
}

} // namespace SHam::Llm