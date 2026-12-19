#include "Tools/RepoMapTool.h"

#include <filesystem>
#include <spdlog/spdlog.h>

namespace fs = std::filesystem;

namespace SHam::Systems {

RepoMapTool::RepoMapTool(Core::WorkingDirectory& wd, Core::Config* cfg)
    : m_wd(wd), m_config(cfg) {}

std::string RepoMapTool::getName() const { return "repo_map"; }

std::string RepoMapTool::getDescription() const {
    return
        "Статическая карта структуры C++-проекта (классы/функции/концепты/enum), "
        "построенная через tree-sitter по всем .h/.cpp файлам текущего проекта. "
        "Используй, чтобы дать модели контекст о структуре кода НЕ читая файлы по одному.\n"
        "Параметры:\n"
        "  - path (опционально, по умолчанию \".\"): подпуть относительно текущей рабочей "
        "директории. По умолчанию \".\" = весь проект.\n"
        "  - max_tokens (опционально, по умолчанию 1500): лимит токенов карты. Увеличь, если "
        "нужен более полный обзор; уменьши, если карта не влезает в контекст.\n"
        "Формат ответа:\n"
        "  <путь>  (<N> entries)\n"
        "  ────────\n"
        "  [L<line>] class <name>\n"
        "    │ <snippet>\n"
        "Пропускает build, .git, external, node_modules, data и др.\n"
        "Если карта пуста (project не инициализирован) — вернётся строка-предупреждение.";
}

nlohmann::json RepoMapTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {
                {"type", "string"},
                {"description", "Подпуть относительно текущей рабочей директории. "
                                "По умолчанию \".\" — весь проект."}
            }},
            {"max_tokens", {
                {"type", "integer"},
                {"description", "Лимит токенов карты (по умолчанию 1500)."}
            }}
        }},
        {"required", nlohmann::json::array({})}
    };
}

std::string RepoMapTool::execute(const nlohmann::json& args) const {
    std::string path = ".";
    int maxTokens = 1500;
    if (args.is_object() && args.contains("path") && args.at("path").is_string())
        path = args.at("path").get<std::string>();
    if (args.is_object() && args.contains("max_tokens") && args.at("max_tokens").is_number_integer())
        maxTokens = args.at("max_tokens").get<int>();

    // Путь относительно рабочей директории процесса (lexically_relative от CWD).
    const fs::path root = m_wd.CurrentDir();
    const fs::path full = root.has_parent_path()
                              ? root.lexically_normal() / path
                              : fs::absolute(path);

    SHam::Systems::RepoMap::RepoMap map;
    map.setEnabled(true);
    map.setMaxTokens(maxTokens);
    map.build(full.string());

    std::string rendered = map.render(full.string());
    if (rendered.empty() || map.getTotalEntryCount() == 0) {
        return "project_map_empty: карта проекта пуста (no .h/.cpp found under '" + full.string() +
               "'). Репо-карта не включена в промпт.";
    }
    return rendered;
}

} // namespace SHam::Systems
