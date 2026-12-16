// ============================================================================
// ToolExecutor.cpp — выполнение вызовов инструментов.
//
// Перенос из LlmClient::ExecuteToolCall (+ резолв MCP-имён "server__tool",
// детект зацикливания, обрезка результата до 20 КБ).
//
// ExecuteToolCallsForIteration остаётся в оркестраторе LlmEngine — там есть
// доступ к input (chatId/clientId для событий) и к ChatStore (сохранение
// шагов текущей итерации).
// ============================================================================

#include "Llm/ToolExecutor.h"
#include "Events/ChatEvents.h"
#include "Tools/ITool.h"
#include "Systems/McpClient.h"
#include "ApprovalManager.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <string>

namespace SHam::Llm {

namespace {
constexpr std::size_t kPreviewLen = 320;

std::string Preview(const std::string& s, std::size_t n = kPreviewLen) {
    return s.size() <= n ? s : s.substr(0, n) + "...";
}
}  // namespace

ToolExecutor::ToolExecutor(ToolRegistry& registry,
                           ToolCallEvent   onCall,
                           ToolResultEvent onResult)
    : m_registry(registry), m_onCall(std::move(onCall)), m_onResult(std::move(onResult)) {}

std::string ToolExecutor::Execute(const Events::ChatMessage&   input,
                                  const std::string&          callId,
                                  const std::string&          name,
                                  const std::string&          arguments,
                                  ToolStep&                   step)
{
    const std::string resolvedCallId = callId.empty() ? name : callId;

    spdlog::debug("[ToolExecutor] ExecuteToolCall name='{}' id='{}' argsEmpty={} argsLen={} first32='{}'",
                  name, resolvedCallId, arguments.empty(), arguments.size(), Preview(arguments));

    // Показываем карточку инструмента в ленте чата ПЕРВОЙ (m_onCall), чтобы пользователь
    // увидел запрос к действию. Затем — HITL gate: единая точка перед выполнением любого
    // инструмента. Воркер-поток (AgentSystem::HandleTask -> LlmEngine::Chat) блокируется здесь,
    // пока пользователь не примет решение. Не размазано по отдельным файлам тулов — централизованно.
    // Конфиг читается заново в каждый IsApprovedForTool, чтобы изменения в tools.require_approval
    // применялись сразу.
    if (m_onCall) {
        Events::ChatToolCall evCall;
        evCall.clientId  = input.clientId;
        evCall.chatId    = input.chatId;
        evCall.callId    = resolvedCallId;
        evCall.name      = name;
        evCall.arguments = arguments;
        m_onCall(evCall);
    }

    auto resolved = m_registry.Resolve(name);
    const auto* tool = resolved && resolved->handle ? static_cast<Systems::ITool*>(resolved->handle) : nullptr;
    if (tool && !SHam::Approval::ApprovalManager::Get().IsApprovedForTool(input.clientId, input.chatId, resolvedCallId, name, arguments)) {
        const std::string rejected =
            "Error: User rejected tool execution. Do not retry this exact action; "
            "ask the user how to proceed.";
        step.callId    = resolvedCallId;
        step.name      = name;
        step.arguments = arguments;
        step.result    = rejected;
        spdlog::info("[ToolExecutor] tool '{}' rejected by user (call={})", name, resolvedCallId);
        return rejected;
        }

    nlohmann::json argsJson;
    try {
        argsJson = nlohmann::json::parse(arguments);
    } catch (const std::exception& e) {
        const std::string err = std::string("Error: bad JSON arguments for tool '")
                              + name + "': " + e.what()
                              + ". Raw arguments: " + Preview(arguments, 200);
        spdlog::warn("[ToolExecutor] {}", err);

        if (m_onResult) {
            Events::ChatToolResult evRes;
            evRes.clientId = input.clientId;
            evRes.chatId   = input.chatId;
            evRes.callId   = resolvedCallId;
            evRes.name     = name;
            evRes.result   = err;
            m_onResult(evRes);
        }

        step.callId    = resolvedCallId;
        step.name      = name;
        step.arguments = arguments;
        step.result    = err;
        return err;
    }

    std::string result;

    if (auto local = m_registry.Resolve(name)) {
        if (local->kind == ResolvedTool::Kind::Local) {
            void* handle = local->handle;
            Systems::ITool* tool  = static_cast<Systems::ITool*>(handle);
            try {
                result = tool->execute(argsJson);
            } catch (const std::exception& e) {
                result = std::string("Error: tool '") + name
                       + "' threw an exception: " + e.what();
                spdlog::error("[ToolExecutor] local tool '{}' threw: {}", name, e.what());
            } catch (...) {
                result = std::string("Error: tool '") + name
                       + "' threw an unknown exception";
                spdlog::error("[ToolExecutor] local tool '{}' threw unknown exception", name);
            }
        } else {
            // MCP
            void* handle = local->handle;
            Systems::McpClient* target = static_cast<Systems::McpClient*>(handle);
            try {
                result = target->CallTool(local->toolName, argsJson);
            } catch (const std::exception& e) {
                result = std::string("Error: MCP tool '") + name
                       + "' threw: " + e.what();
                spdlog::error("[ToolExecutor] MCP tool '{}' (server '{}') threw: {}",
                              local->toolName, local->serverId, e.what());
            } catch (...) {
                result = std::string("Error: MCP tool '") + name
                       + "' threw unknown exception";
                spdlog::error("[ToolExecutor] MCP tool '{}' (server '{}') threw unknown exception",
                              local->toolName, local->serverId);
            }
        }
    } else {
        result = "Error: tool '" + name + "' not found (no local tool, no matching MCP namespace)";
        spdlog::warn("[ToolExecutor] tool '{}' not found", name);
    }

    constexpr std::size_t kMaxToolResultBytes = 20 * 1024;
    if (result.size() > kMaxToolResultBytes) {
        const std::size_t originalSize = result.size();
        result.resize(kMaxToolResultBytes);
        result += "\n\n... [Result truncated: " + std::to_string(originalSize)
                + " bytes total, showing first " + std::to_string(kMaxToolResultBytes)
                + ". Use more specific parameters (path/pattern/glob) to narrow the result.]";
        spdlog::warn("[ToolExecutor] tool '{}' result truncated {} -> {} bytes",
                     name, originalSize, kMaxToolResultBytes);
    }

    if (m_onResult) {
        Events::ChatToolResult evRes;
        evRes.clientId = input.clientId;
        evRes.chatId   = input.chatId;
        evRes.callId   = resolvedCallId;
        evRes.name     = name;
        evRes.result   = result;
        m_onResult(evRes);
    }

    step.callId    = resolvedCallId;
    step.name      = name;
    step.arguments = arguments;
    step.result    = result;

    spdlog::debug("[ToolExecutor] tool_call done name='{}' id='{}' result={} bytes first32='{}'",
                  name, resolvedCallId, result.size(), Preview(result));
    return result;
}

bool ToolExecutor::IsLooping(const std::string& name, const std::string& arguments) {
    const std::string sig = name + "|" + arguments;
    auto& repeatCnt = m_repeats[sig];
    ++repeatCnt;

    if (repeatCnt > kMaxRepeats) {
        spdlog::error("[ToolExecutor] tool-loop detected: '{}' called {} times "
                      "with same args in one turn. Aborting.",
                      name, repeatCnt);
        return true;
    }
    return false;
}

void ToolExecutor::ResetTurn() { m_repeats.clear(); }

} // namespace SHam::Llm
