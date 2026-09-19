#include "Systems/Tools/ListDirTool.h"

#include <algorithm>
#include <filesystem>
#include <sstream>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string ListDirTool::getName() const { return "list_dir"; }

std::string ListDirTool::getDescription() const {
    return "Перечисляет имена файлов и папок в директории проекта.";
}

nlohmann::json ListDirTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {"type", "string"},
                   {"description", "Путь относительно корня проекта"}}
        }},
        {"required", nlohmann::json::array({"path"})}
    };
}

std::string ListDirTool::execute(const nlohmann::json& args) const {
    std::string path = args.value("path", "");
    if (path.empty()) path = ".";   // по умолчанию — корень проекта

    const std::filesystem::path root = std::filesystem::current_path();
    std::error_code ec;
    auto abs = (root / path).lexically_normal();
    if (abs != root && abs.parent_path() != root)
        return "Error: path escapes the project root: '" + path + "'";

    std::vector<std::string> names;
    for (auto& e : std::filesystem::directory_iterator(abs, ec)) {
        if (ec) break;
        names.push_back(e.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    if (names.empty())
        return "Error: directory empty or not found: " + abs.string();

    std::string out = abs.string() + "\n";
    for (auto& n : names) out += "  " + n + "\n";
    return out;
}
}