#pragma once

// ============================================================================
// MessageAssembler.h — сборка канонического массива сообщений.
//
// Вынесено из LlmClient::BuildMessages: system + user + assistant(tool_calls)
// + tool(tool_call_id), плюс заглушки старых tool-результатов (см.
// ContextBudget) и multimodal-контент (text + image_url).
//
// TODO(impl): перенести 1:1. ВНИМАНИЕ — оригинальная BuildMessages помечена
//             в коде как экспериментальная («не удалять не менять»).
//             Переносить как есть, без переписывания логики.
// TODO(impl): вынести BuildContent (text + image_url) в отдельный хелпер.
// ============================================================================

#include "Llm/ContextBudget.h"
#include "Llm/LlmTypes.h"

#include <functional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace SHam::Llm {

struct AssembleParams {
    std::string systemPrompt;
    bool        vision = true;
    // Картинки текущего хода (data-URL) — только для последнего user-сообщения.
    std::vector<std::string> currentImages;
    // Резолв вложения → data-URL (для истории). Задаётся снаружи,
    // чтобы слой Llm не зависел от ChatStore.
    std::function<std::string(const std::string& file)> resolveAttachment;
};

nlohmann::json AssembleMessages(const std::vector<BudgetMessage>& history,
                                const AssembleParams&           params,
                                const BudgetResult&             budget);

} // namespace SHam::Llm
