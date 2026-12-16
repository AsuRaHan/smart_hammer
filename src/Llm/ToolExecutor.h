#pragma once

// ============================================================================
// ToolExecutor.h — выполнение вызовов инструментов.
//
// Вынесено из LlmClient::ExecuteToolCall и ExecuteToolCallsForIteration:
// парсинг аргументов, проброс событий onToolCall/onToolResult, обрезка
// результата до 20 КБ, детект зацикливания ("name|arguments" → счётчик).
//
// TODO(impl): перенести 1:1.
// TODO(impl): счётчик зацикливания (m_toolCallRepeats) держим здесь, он
//             сбрасывается один раз на turn — значит нужен метод ResetTurn().
// ============================================================================

#include "Events/ChatEvents.h"
#include "Llm/LlmTypes.h"
#include "Llm/ToolRegistry.h"
#include "Systems/ChatStore.h"
#include "Systems/McpClient.h"
#include "Tools/ITool.h"
#include "ApprovalManager.h"
#include "Core/Config.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam::Llm {

struct ToolStep {
    std::string callId;
    std::string name;
    std::string arguments;
    std::string result;
};

using ToolCallEvent   = std::function<void(const Events::ChatToolCall&)>;
using ToolResultEvent = std::function<void(const Events::ChatToolResult&)>;

class ToolExecutor {
public:
    static constexpr std::size_t kMaxToolResultBytes = 20 * 1024;
    static constexpr int         kMaxRepeats         = 300;

    // Список инструментов, требующих подтверждения (HITL). Загружается из конфига
    // "tools.require_approval" один раз в конструкторе. edit_file/write_file/read-only
    // по умолчанию не входят — работают автономно.
    ToolExecutor(ToolRegistry& registry,
                 ToolCallEvent   onCall,
                 ToolResultEvent onResult);

    // Выполнить один вызов. Возвращает текст результата (или ошибку).
    std::string Execute(const Events::ChatMessage&   input,
                        const std::string&          callId,
                        const std::string&          name,
                        const std::string&          arguments,
                        ToolStep&                   step);

    // Счётчик повторов одного и того же вызова за turn.
    bool IsLooping(const std::string& name, const std::string& arguments);
    void ResetTurn();

private:
    ToolRegistry&  m_registry;
    ToolCallEvent   m_onCall;
    ToolResultEvent m_onResult;
    std::unordered_map<std::string, int> m_repeats;
};

} // namespace SHam::Llm
