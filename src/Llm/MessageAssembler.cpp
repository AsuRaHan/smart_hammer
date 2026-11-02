// ============================================================================
// MessageAssembler.cpp — сборка канонического массива сообщений.
//
// Перенос из LlmClient::BuildMessages (строки ~398..470, ШАГ 3):
//   • system + user + assistant(tool_calls) + tool(tool_call_id),
//   • заглушки старых tool-результатов,
//   • multimodal-контент (text + image_url).
//
// Порт 1:1 — логика сохранена, только контекст (namespace LlmEngine) и
// источник данных (params.systemPrompt / params.vision / params.currentImages /
// params.resolveAttachment вместо m_cfg / input).
// ============================================================================

#include "Llm/MessageAssembler.h"

#include "Llm/ContextBudget.h"

#include <algorithm>
#include <string>

namespace SHam::Llm {

namespace {
// BuildContent: text → строка; с url → multimodal [{type:text},{type:image_url,image_url:{url}}].
nlohmann::json BuildContent(const std::string& text,
                            const std::vector<std::string>& urls)
{
    if (urls.empty())
        return nlohmann::json(text);

    nlohmann::json content = nlohmann::json::array();
    content.push_back({"type": "text", "text": text});
    for (const auto& url : urls)
        content.push_back({"type": "image_url", "image_url": {"url": url}});
    return content;
}

// ============================================================================
// ШАГ 3: сборка сообщений.
// ============================================================================
nlohmann::json AssembleMessages(const std::vector<BudgetMessage>& history,
                                const AssembleParams&            params,
                                const BudgetResult&              budget)
{
    nlohmann::json messages = nlohmann::json::array();

    // system (всегда в начале; участвует в budget как systemPromptBytes).
    if (!params.systemPrompt.empty())
        messages.push_back({{"role", "system"}, {"content", params.systemPrompt}});

    const std::string& systemPrompt = params.systemPrompt;
    const bool         vision        = params.vision;
    const auto&        currentImages = params.currentImages;

    for (std::size_t i = budget.startIndex; i < history.size(); ++i) {
        const auto& m = history[i];
        const bool stub = budget.stubTool[i];

        // --- user / system ---
        if (m.role == "user" || m.role == "system") {
            const bool isCurrentTurn = (m.role == "user") && (i + 1 == history.size());

            if (!m.attachments.empty()) {
                // Вложения: multimodal (текущий ход + vision), иначе [image: имя].
                if (isCurrentTurn && vision) {
                    messages.push_back({{"role", m.role},
                                        {"content", BuildContent(m.content, currentImages)}});
                } else {
                    std::string text = m.content;
                    for (const auto& path : m.attachments) {
                        std::string name = path;
                        if (auto slash = name.find_last_of('/'); slash != std::string::npos)
                            name = name.substr(slash + 1);
                        text += " [image: " + name + "]";
                    }
                    messages.push_back({{"role", m.role}, {"content", text}});
                }
            } else {
                messages.push_back({{"role", m.role}, {"content", m.content}});
            }
            continue;
        }

        // --- assistant ---
        if (m.role == "assistant") {
            nlohmann::json msg = {{"role", "assistant"}};
            msg["content"] = m.content.empty() ? nlohmann::json(nullptr)
                                               : nlohmann::json(m.content);
            if (m.hasToolCalls && m.toolCalls.is_array() && !m.toolCalls.empty())
                msg["tool_calls"] = m.toolCalls;
            messages.push_back(std::move(msg));
            continue;
        }

        // --- tool (сжатие старого результата) ---
        if (m.role == "tool") {
            std::string content;
            if (stub) {
                // Заглушка: сообщаем модели, что данные были, но убраны для экономии.
                const std::size_t origSize = m.content.size();
                content = "[tool result removed to save context: "
                         + std::to_string(origSize)
                         + " bytes. Call the tool again if you need this data.]";
            } else {
                content = m.content;
            }
            messages.push_back({
                {"role",         "tool"},
                {"tool_call_id", m.toolCallId},
                {"content",      std::move(content)}
            });
            continue;
        }

        // Прочие роли — пропускаем.
    }

    // Аварийный путь: нет ни одного user.
    const bool hasUserTurn = std::any_of(messages.begin(), messages.end(),
        [](const auto& m) { return m.value("role", "") == "user"; });
    if (!hasUserTurn) {
        std::vector<std::string> urls;
        if (!currentImages.empty() && vision)
            urls = currentImages;
        messages.push_back({{"role", "user"}, {"content", BuildContent("", urls)}});
    }

    return messages;
}

} // namespace SHam::Llm
