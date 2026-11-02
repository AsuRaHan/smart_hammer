#pragma once

// ============================================================================
// ToolRegistry.h — реестр инструментов: локальные + MCP.
//
// Вынесено из LlmClient::FindLocalTool и резолва MCP-имён:
// имена MCP-тулов префиксуются как "<serverId>__<toolName>".
//
// TODO(impl): перенести резолв имени без изменения нейминга.
// TODO(impl): собрать ToolSpec для всех зарегистрированных инструментов
//             (сейчас — в конструкторе LlmClient).
// ============================================================================

#include "Events/ChatEvents.h"
#include "Llm/LlmTypes.h"
#include "Systems/ChatStore.h"
#include "Systems/McpClient.h"
#include "Tools/ITool.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace SHam::Llm {

class Systems::McpClient; // forward, чтобы не тянуть заголовок

// Найденный инструмент: либо локальный, либо MCP.
struct ResolvedTool {
    enum class Kind { Local, Mcp } kind = Kind::Local;
    void*       handle = nullptr;      // ITool* или McpClient*
    std::string serverId;              // только для Kind::Mcp
    std::string toolName;              // имя без префикса (для MCP)
};

class ToolRegistry {
public:
    static constexpr const char* kNamespaceSep = "__";

    explicit ToolRegistry(std::vector<std::shared_ptr<Systems::ITool>> localTools,
                          std::vector<std::unique_ptr<Systems::McpClient>> mcpClients);

    // Полный список схем для отправки модели.
    std::vector<ToolSpec> BuildSpecs() const;

    // Найти инструмент по имени модели ("read_file" или "server__tool").
    std::optional<ResolvedTool> Resolve(const std::string& name) const;

    std::size_t McpServersCount() const;
    std::vector<std::string> ServerIds() const;

private:
    std::vector<std::shared_ptr<Systems::ITool>> m_localTools;
    std::vector<std::unique_ptr<Systems::McpClient>>    m_mcp;
    std::vector<ToolSpec>                       m_specs;
};

} // namespace SHam::Llm
