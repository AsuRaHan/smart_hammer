// ============================================================================
// ToolRegistry.cpp — реестр инструментов: локальные + MCP.
//
// Перенос из LlmClient::LlmClient (сборка m_specs) + встраивание резолва
// MCP-имён (префикс "server__tool"). Резолв имени без изменения нейминга:
//   - локальный  → имя как есть (getName());
//   - MCP        → "<serverId>__<toolName>" (то же, что и в BuildSpecs).
// ============================================================================

#include "Llm/ToolRegistry.h"

#include "Events/ChatEvents.h"
#include "Tools/ITool.h"
#include "Systems/McpClient.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <string>

namespace SHam::Llm {

ToolRegistry::ToolRegistry(std::vector<std::shared_ptr<Systems::ITool>> localTools,
                           std::vector<std::unique_ptr<Systems::McpClient>> mcpClients)
    : m_localTools(std::move(localTools)),
      m_mcp(std::move(mcpClients)) {
    for (const auto& t : m_localTools)
        m_specs.push_back({t->getName(), t->getDescription(), t->getParameters()});

    const std::string nsSep = kNamespaceSep;
    for (const auto& client : m_mcp) {
        if (!client) continue;
        const std::string serverId = client->GetServerId();

        for (const auto& t : client->GetTools()) {
            std::string prefixedName = serverId + nsSep + t.name;
            m_specs.push_back({prefixedName, t.description, t.input_schema});
            spdlog::info("[ToolRegistry] Registered tool '{}' as '{}' (server '{}')",
                         t.name, prefixedName, serverId);
        }
    }
}

std::vector<ToolSpec> ToolRegistry::BuildSpecs() const { return m_specs; }

std::optional<ResolvedTool> ToolRegistry::Resolve(const std::string& name) const {
    // Локальный инструмент — имя без префикса.
    for (const auto& t : m_localTools)
        if (t->getName() == name)
            return ResolvedTool{ResolvedTool::Kind::Local, t.get(), "", name};

    // MCP — имя в формате "<serverId>__<toolName>".
    if (const auto pos = name.find(kNamespaceSep); pos != std::string::npos) {
        const std::string serverId = name.substr(0, pos);
        const std::string toolName = name.substr(pos + std::string(kNamespaceSep).size());

        for (const auto& c : m_mcp) {
            if (!c) continue;
            if (c->GetServerId() == serverId) {
                void* handle = c.get();
                return ResolvedTool{ResolvedTool::Kind::Mcp, handle, serverId, toolName};
            }
        }
    }

    return std::nullopt;
}

std::size_t ToolRegistry::McpServersCount() const {
    std::size_t count = 0;
    for (const auto& c : m_mcp)
        if (c) ++count;
    return count;
}

std::vector<std::string> ToolRegistry::ServerIds() const {
    std::vector<std::string> ids;
    for (const auto& c : m_mcp)
        if (c) ids.push_back(c->GetServerId());
    return ids;
}

} // namespace SHam::Llm
