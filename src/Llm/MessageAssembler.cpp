#include "Llm/MessageAssembler.h"
#include "Llm/ContextBudget.h"
#include <algorithm>
#include <string>

namespace SHam::Llm {

// Вспомогательная функция может остаться в анонимном пространстве имен
namespace {
nlohmann::json BuildContent(const std::string& text, const std::vector<std::string>& urls) {
    if (urls.empty()) return nlohmann::json(text);
    nlohmann::json content = nlohmann::json::array();
    content.push_back({{"type", "text"}, {"text", text}});
    for (const auto& url : urls) {
        content.push_back({{"type", "image_url"}, {"image_url", {{"url", url}}}});
    }
    return content;
}
} // namespace (анонимное)

// А ЭТА ФУНКЦИЯ ДОЛЖНА БЫТЬ В ОБЫЧНОМ NAMESPACE
nlohmann::json AssembleMessages(const std::vector<BudgetMessage>& history, const AssembleParams& params, const BudgetResult& budget) {
    nlohmann::json messages = nlohmann::json::array();
    if (!params.systemPrompt.empty()) messages.push_back({{"role", "system"}, {"content", params.systemPrompt}});

    for (std::size_t i = budget.startIndex; i < history.size(); ++i) {
        const auto& m = history[i];
        const bool stub = budget.stubTool[i];

        if (m.role == "user" || m.role == "system") {
            const bool isCurrentTurn = (m.role == "user") && (i + 1 == history.size());
            if (!m.attachments.empty()) {
                if (isCurrentTurn && params.vision) {
                    messages.push_back({{"role", m.role}, {"content", BuildContent(m.content, params.currentImages)}});
                } else {
                    std::string text = m.content;
                    for (const auto& path : m.attachments) {
                        std::string name = path;
                        if (auto slash = name.find_last_of('/'); slash != std::string::npos) name = name.substr(slash + 1);
                        text += " [image: " + name + "]";
                    }
                    messages.push_back({{"role", m.role}, {"content", text}});
                }
            } else {
                messages.push_back({{"role", m.role}, {"content", m.content}});
            }
            continue;
        }

        if (m.role == "assistant") {
            nlohmann::json msg = {{"role", "assistant"}};
            msg["content"] = m.content.empty() ? nlohmann::json(nullptr) : nlohmann::json(m.content);
            if (m.hasToolCalls) msg["tool_calls"] = m.toolCalls;
            messages.push_back(std::move(msg));
            continue;
        }

        if (m.role == "tool") {
            std::string content = stub ? "[tool result removed to save context: " + std::to_string(m.content.size()) + " bytes. Call the tool again if you need this data.]" : m.content;
            messages.push_back({{"role", "tool"}, {"tool_call_id", m.toolCallId}, {"content", content}});
            continue;
        }
    }

    bool hasUser = std::any_of(messages.begin(), messages.end(), [](const auto& m) { return m.value("role", "") == "user"; });
    if (!hasUser) {
        std::vector<std::string> urls = params.vision ? params.currentImages : std::vector<std::string>{};
        messages.push_back({{"role", "user"}, {"content", BuildContent("", urls)}});
    }

    return messages;
}

} // namespace SHam::Llm