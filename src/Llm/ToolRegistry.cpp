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

#include <unordered_set>

namespace SHam::Llm {

ToolRegistry::ToolRegistry(std::vector<std::shared_ptr<Systems::ITool>> localTools,
                           std::vector<std::unique_ptr<Systems::McpClient>> mcpClients)
    : m_localTools(std::move(localTools)),
      m_mcp(std::move(mcpClients)) {
    RebuildSpecs();
}

// Собрать ToolSpec для одного тула (локального или MCP) без учёта включённости.
static ToolSpec MakeSpec(const std::string& name, const std::string& description,
                          const nlohmann::json& parameters) {
    return ToolSpec{name, description, parameters};
}

std::vector<ToolSpec> ToolRegistry::CollectAllSpecs() {
    std::vector<ToolSpec> result;

    for (std::size_t i = 0; i < m_localTools.size(); ++i) {
        const auto& t = m_localTools[i];
        result.push_back(MakeSpec(t->getName(), t->getDescription(), t->getParameters()));
    }

    const std::string nsSep = kNamespaceSep;
    for (std::size_t j = 0; j < m_mcp.size(); ++j) {
        auto& client = m_mcp[j];
        if (!client) continue;
        const std::string serverId = client->GetServerId();
        for (std::size_t k = 0; k < client->GetTools().size(); ++k) {
            const auto& t = client->GetTools()[k];
            const std::string prefixedName = serverId + nsSep + t.name;
            result.push_back(MakeSpec(prefixedName, t.description, t.input_schema));
        }
    }

    return result;
}

void ToolRegistry::RebuildSpecs() {
    m_specs.clear();

    // Спящие тулы — для которых по текущей включённости схема не уходит в промпт.
    std::vector<const char*> sleeping;

    auto specs = CollectAllSpecs();
    for (auto& spec : specs) {
        if (!IsToolEnabled(spec.name)) {
            sleeping.push_back(spec.name.c_str());
            continue;
        }

        // Для manage_tools в режиме «только включённые» с непустым списком спящих
        // дописываем компактное описание «что сейчас выключено», чтобы модель
        // знала, как разбудить остальные, без отдельного вызова list.
        if (spec.name == "manage_tools" && m_filterEnabled && !sleeping.empty()) {
            std::string tail = "\nСейчас выключены (можно включить через enable): ";
            for (std::size_t i = 0; i < sleeping.size(); ++i) {
                if (i) tail += ", ";
                tail += sleeping[i];
            }
            spec.description += tail;
        }

        m_specs.push_back(spec);
    }
}

std::vector<ToolSpec> ToolRegistry::BuildSpecs() const { return m_specs; }

bool ToolRegistry::IsToolEnabled(const std::string& name) const {
    // Режим «всё включено» (по умолчанию или без default_enabled) — доступ.
    if (!m_filterEnabled) return true;

    if (name == "manage_tools") return true;

    return m_enabledTools.count(name) > 0;
}

std::vector<ToolEntry> ToolRegistry::AllToolEntries() const {
    std::vector<ToolEntry> result;

    const std::string nsSep = kNamespaceSep;
    for (std::size_t i = 0; i < m_localTools.size(); ++i) {
        const auto& t = m_localTools[i];
        result.push_back(ToolEntry{
            t->getName(),
            t->getDescription(),
            IsToolEnabled(t->getName()),
            "local"});
    }

    for (std::size_t j = 0; j < m_mcp.size(); ++j) {
        auto& client = m_mcp[j];
        if (!client) continue;
        const std::string serverId = client->GetServerId();
        for (std::size_t k = 0; k < client->GetTools().size(); ++k) {
            const auto& t = client->GetTools()[k];
            const std::string prefixedName = serverId + nsSep + t.name;
            result.push_back(ToolEntry{
                prefixedName,
                t.description,
                IsToolEnabled(prefixedName),
                "mcp"});
        }
    }

    return result;
}

void ToolRegistry::RegisterTool(std::shared_ptr<Systems::ITool> tool) {
    m_localTools.push_back(std::move(tool));
    RebuildSpecs();
}

void ToolRegistry::SetDefaultEnabled(const std::vector<std::string>& names) {
    if (names.empty()) {
        m_filterEnabled = false;
        m_defaultEnabled.clear();
        m_enabledTools.clear();
    } else {
        m_filterEnabled = true;
        m_defaultEnabled = std::unordered_set<std::string>(names.begin(), names.end());
        m_enabledTools = std::unordered_set<std::string>(names.begin(), names.end());
    }
    RebuildSpecs();
}

void ToolRegistry::ResetToDefault() {
    m_enabledTools = m_defaultEnabled;
    RebuildSpecs();
}

std::vector<std::string> ToolRegistry::EnableTools(const std::vector<std::string>& names) {
    std::vector<std::string> enabled;
    for (const auto& name : names) {
        if (IsRegisteredTool(name)) {
            m_enabledTools.insert(name);
            enabled.push_back(name);
        }
    }
    RebuildSpecs();
    return enabled;
}

std::vector<std::string> ToolRegistry::DisableTools(const std::vector<std::string>& names) {
    std::vector<std::string> disabled;
    for (const auto& name : names) {
        // manage_tools выключать нельзя — иначе модель заперёт себя.
        if (name == "manage_tools") continue;
        if (m_enabledTools.erase(name) > 0)
            disabled.push_back(name);
    }
    RebuildSpecs();
    return disabled;
}

std::optional<ResolvedTool> ToolRegistry::Resolve(const std::string& name) const {
    // Локальный инструмент — имя без префикса.
    for (std::size_t i = 0; i < m_localTools.size(); ++i) {
        if (m_localTools[i]->getName() == name)
            return ResolvedTool{ResolvedTool::Kind::Local, m_localTools[i].get(), "", name};
    }

    // MCP — имя в формате "<serverId>__<toolName>".
    if (const auto pos = name.find(kNamespaceSep); pos != std::string::npos) {
        const std::string serverId = name.substr(0, pos);
        const std::string toolName = name.substr(pos + std::string(kNamespaceSep).size());

        for (std::size_t j = 0; j < m_mcp.size(); ++j) {
            auto& c = m_mcp[j];
            if (!c) continue;
            if (c->GetServerId() == serverId) {
                void* handle = c.get();
                return ResolvedTool{ResolvedTool::Kind::Mcp, handle, serverId, toolName};
            }
        }
    }

    return std::nullopt;
}

bool ToolRegistry::IsRegisteredTool(const std::string& name) const {
    for (std::size_t i = 0; i < m_localTools.size(); ++i) {
        if (m_localTools[i]->getName() == name) return true;
    }
    for (std::size_t j = 0; j < m_mcp.size(); ++j) {
        auto& c = m_mcp[j];
        if (!c) continue;
        for (std::size_t k = 0; k < c->GetTools().size(); ++k)
            if (c->GetServerId() + kNamespaceSep + c->GetTools()[k].name == name) return true;
    }
    return false;
}

std::string ToolRegistry::ListToolsSummary() const {
    std::string out;
    for (const auto& name : ListToolNames()) {
        const auto state = IsToolEnabled(name) ? "[ВКЛ]" : "[ВЫКЛ]";
        out += state;
        out += " " + name;
        const auto desc = FindDescription(name);
        if (!desc.empty()) {
            out += " — " + desc;
        }
        out += "\n";
    }
    return out;
}

std::string ToolRegistry::FindDescription(const std::string& name) const {
    for (std::size_t i = 0; i < m_localTools.size(); ++i) {
        if (m_localTools[i]->getName() == name)
            return m_localTools[i]->getDescription();
    }
    const std::string nsSep = kNamespaceSep;
    for (std::size_t j = 0; j < m_mcp.size(); ++j) {
        const auto& client = m_mcp[j];
        if (!client) continue;
        for (std::size_t k = 0; k < client->GetTools().size(); ++k) {
            if (client->GetServerId() + nsSep + client->GetTools()[k].name == name)
                return client->GetTools()[k].description;
        }
    }
    return {};
}

std::vector<std::string> ToolRegistry::ListToolNames() const {
    std::vector<std::string> names;
    for (std::size_t i = 0; i < m_localTools.size(); ++i)
        names.push_back(m_localTools[i]->getName());
    const std::string nsSep = kNamespaceSep;
    for (std::size_t j = 0; j < m_mcp.size(); ++j) {
        const auto& c = m_mcp[j];
        if (!c) continue;
        for (std::size_t k = 0; k < c->GetTools().size(); ++k)
            names.push_back(c->GetServerId() + nsSep + c->GetTools()[k].name);
    }
    return names;
}

std::size_t ToolRegistry::McpServersCount() const {
    std::size_t count = 0;
    for (std::size_t j = 0; j < m_mcp.size(); ++j)
        if (m_mcp[j]) ++count;
    return count;
}

std::vector<std::string> ToolRegistry::ServerIds() const {
    std::vector<std::string> ids;
    for (std::size_t j = 0; j < m_mcp.size(); ++j)
        if (m_mcp[j]) ids.push_back(m_mcp[j]->GetServerId());
    return ids;
}

} // namespace SHam::Llm
