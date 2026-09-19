#include "Systems/Tools/WriteFileTool.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string WriteFileTool::getName() const { return "write_file"; }

std::string WriteFileTool::getDescription() const {
    return "Пишет (перезаписывает) текстовый файл в корень проекта.";
}

nlohmann::json WriteFileTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path",   {"type", "string"},  {"description", "Путь относительно корня"}},
            {"content", {"type", "string"}, {"description", "Содержимое файла"}}
        }},
        {"required", nlohmann::json::array({"path", "content"})}
    };
}

std::string WriteFileTool::execute(const nlohmann::json& args) const {
    std::string path   = args.value("path", "");
    std::string content = args.value("content", "");
    if (path.empty()) return "Error: empty path";

    const std::filesystem::path root = std::filesystem::current_path();
    std::error_code ec;
    auto abs = (root / path).lexically_normal();
    if (abs != root && abs.parent_path() != root)
        return "Error: path escapes the project root: '" + path + "'";
    if (abs.has_parent_path())
        std::filesystem::create_directories(abs.parent_path(), ec);
    if (ec) return "Error: cannot create dirs for " + abs.string();

    std::ofstream f(abs, std::ios::binary | std::ios::trunc);
    if (!f) return "Error: cannot write " + abs.string();
    f << content;
    return "OK: wrote " + abs.string() + " (" + std::to_string(content.size()) + " bytes)";
}
}