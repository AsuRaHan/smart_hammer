#include "Systems/Tools/ReadFileTool.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string ReadFileTool::getName() const { return "read_file"; }

std::string ReadFileTool::getDescription() const {
    return "Читает содержимое текстового файла из корня проекта.";
}

nlohmann::json ReadFileTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {"type", "string"},
                   {"description", "Путь относительно корня проекта"}}
        }},
        {"required", nlohmann::json::array({"path"})}
    };
}

std::string ReadFileTool::execute(const nlohmann::json& args) const {
    std::string path = args.value("path", "");
    if (path.empty()) return "Error: empty path";

    const std::filesystem::path root = std::filesystem::current_path();
    std::error_code ec;
    auto abs = (root / path).lexically_normal();
    if (abs != root && abs.parent_path() != root)
        return "Error: path escapes the project root: '" + path + "'";
    if (!std::filesystem::is_regular_file(abs, ec))
        return "Error: not a file: " + abs.string();

    std::ifstream f(abs, std::ios::binary);
    if (!f) return "Error: cannot open " + abs.string();
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
}