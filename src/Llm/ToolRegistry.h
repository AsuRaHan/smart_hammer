#pragma once

// ============================================================================
// ToolRegistry.h — реестр инструментов: локальные + MCP.
//
// Вынесено из LlmClient::FindLocalTool и резолва MCP-имён:
// имена MCP-тулов префиксуются как "<serverId>__<toolName>".
//
// TODO(impl): перенести резолв имени без изменения нейминга.
//             Сборка ToolSpec для всех инструментов + динамическая фильтрация
//             (enable/disable) через RebuildSpecs().
// ============================================================================

#include "Events/ChatEvents.h"
#include "Llm/LlmTypes.h"
#include "Systems/ChatStore.h"
#include "Systems/McpClient.h"
#include "Tools/ITool.h"

#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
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

// Публикуемый записной инструмент для фронтенда (все тулы + состояние).
struct ToolEntry {
    std::string name;        // для MCP — с префиксом "<serverId>__<toolName>"
    std::string description;
    bool        enabled = false;
    std::string kind = "local"; // "local" или "mcp"
};

class ToolRegistry {
public:
    static constexpr const char* kNamespaceSep = "__";

    explicit ToolRegistry(std::vector<std::shared_ptr<Systems::ITool>> localTools,
                          std::vector<std::unique_ptr<Systems::McpClient>> mcpClients);

    // Полный список схем для отправки модели.
    std::vector<ToolSpec> BuildSpecs() const;

    // Динамическая фильтрация (Tool Search / Lazy Tool Loading).
    // Регистрация доп. тула (например, после его подключения).
    void RegisterTool(std::shared_ptr<Systems::ITool> tool);

    // Устанавливает стартовый набор включённых тулов (tools.default_enabled из конфига).
    // Пустой список — режим «всё включено».
    void SetDefaultEnabled(const std::vector<std::string>& names);

    // Возвращает всё к стартовому набору (смена чата).
    void ResetToDefault();

    // Включает перечисленные тулы. Возвращает список реально включённых (отфильтрованный).
    std::vector<std::string> EnableTools(const std::vector<std::string>& names);

    // Выключает перечисленные тулы. Возвращает список реально выключённых (отфильтрованный).
    // manage_tools выключать нельзя — иначе модель заперёт себя.
    std::vector<std::string> DisableTools(const std::vector<std::string>& names);

    // Краткая строка-сводка: для каждого тула [ВКЛ]/[ВЫКЛ] + первая строка описания.
    std::string ListToolsSummary() const;

    // true, если схема тула с именем сейчас уходит в промпт.
    bool IsToolEnabled(const std::string& name) const;

    // Публичный аксессор: список ВСЕХ инструментов (включая «спящих» и «забаненных»),
    // с актуальным флагом enabled. Для MCP — имя с префиксом "<serverId>__<toolName>".
    std::vector<ToolEntry> AllToolEntries() const;

    // Найти инструмент по имени модели ("read_file" или "server__tool").
    std::optional<ResolvedTool> Resolve(const std::string& name) const;

    std::size_t McpServersCount() const;
    std::vector<std::string> ServerIds() const;

private:
    std::vector<std::shared_ptr<Systems::ITool>> m_localTools;
    std::vector<std::unique_ptr<Systems::McpClient>>    m_mcp;
    std::vector<ToolSpec>                       m_specs;

    void RebuildSpecs();

    // Собрать ToolSpec для всех инструментов (с учётом включённости — только включённые).
    std::vector<ToolSpec> CollectAllSpecs();

    // Приватные хелперы для фильтрации и сводки.
    bool IsRegisteredTool(const std::string& name) const;
    std::vector<std::string> ListToolNames() const;
    std::string FindDescription(const std::string& name) const;

    // Модель-управляемый фильтр (tools.default_enabled). true = только включённые идут в промпт.
    bool m_filterEnabled = false;
    std::unordered_set<std::string> m_defaultEnabled;
    std::unordered_set<std::string> m_enabledTools;
};

} // namespace SHam::Llm
