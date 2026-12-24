#pragma once

// ============================================================================
// ContextBudget.h — расчёт бюджета контекста (чистая функция, без HTTP).
//
// Вынесено из LlmClient::BuildMessages (строки ~247..392): stub старых
// tool-результатов, откат до границы user/system, жёсткий кап по числу
// сообщений, оценка размера в токенах.
//
// Ценность: считается без сети и без JSON → тестируется тривиально.
//
// TODO(impl): перенести 1:1 из BuildMessages, сохраняя все warn-сообщения.
// TODO(impl): вынести константы (kBytesPerToken, kStubMaxChars,
//             kHardMaxMessages, kMaxRollback) в отдельный Config.
// ============================================================================

#include <cstddef>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace SHam::Llm {

// Минимальный вид сообщения, нужный для расчёта бюджета.
// Дублирует часть Systems::StoredMessage намеренно: слой Llm не должен
// зависеть от ChatStore. Конвертация — в MessageAssembler.
struct BudgetMessage {
    std::string role;      // "user" | "assistant" | "tool" | "system"
    std::string content;
    std::string reasoning;
    bool        hasToolCalls = false;
    std::size_t toolCallsBytes = 0;
    // Содержимое tool_calls (для ассистента) и id вызова (для tool).
    nlohmann::json toolCalls;
    std::string    toolCallId;
    // Путь к вложению (для user/system). Вложение → [image: имя] / multimodal.
    std::vector<std::string> attachments;
};

struct BudgetParams {
    std::size_t nCtx             = 262144;
    std::size_t maxTokens        = 262144;
    std::size_t safetyMargin     = 4000;
    std::size_t recentToolResultsFull = 6;
    std::size_t systemPromptBytes = 0;
    std::size_t toolsSchemaBytes  = 0;   // суммарный размер схем инструментов

    // Экономайзер контекста: true = сжимать старые tool-результаты при необходимости,
    // false = старые tool-результаты не сжимаются (только отсечение с начала истории).
    bool contextEconomy = true;

    // Константы расчёта бюджета контекста (вынесены из BuildMessages)
    static constexpr std::size_t kStubMaxChars     = 240;
    static constexpr std::size_t kBytesPerToken    = 3;
    static constexpr std::size_t kHardMaxMessages  = 80;
    static constexpr std::size_t kMaxRollback      = 20;
};

struct BudgetResult {
    std::size_t startIndex       = 0;   // с какого сообщения history включать
    std::size_t promptBudget     = 0;   // доступный бюджет промпта (в токенах)
    std::size_t estimatedTokens  = 0;   // оценка занятого места
    std::size_t stubbedToolResults = 0; // сколько tool-результатов сжато
    bool        maxTokensExceedsCtx = false;   // max_tokens >= n_ctx (предупреждение)
    // Маска stub tool-результатов (history.size(), bool) — для сборки в MessageAssembler.
    std::vector<bool> stubTool;
};

// Какие tool-результаты сжимать в заглушку.
std::vector<bool> ComputeStubMask(const std::vector<BudgetMessage>& history,
                                   std::size_t                       recentFull);

BudgetResult ComputeBudget(const std::vector<BudgetMessage>& history,
                            const BudgetParams&               params);

} // namespace SHam::Llm
