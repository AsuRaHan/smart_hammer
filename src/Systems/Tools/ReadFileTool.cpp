#include "Systems/Tools/ReadFileTool.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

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
    if (path.empty()) {
        // пустой path = показать файлы корня проекта, чтобы модель поняла, что читать.
        // иначе tool-loop: пустой path -> "Error: empty path" -> зацикливание.
        const std::filesystem::path root = std::filesystem::current_path();
        std::error_code ec;
        std::vector<std::string> files;
        for (auto& e : std::filesystem::directory_iterator(root, ec)) {
            if (ec) break;
            if (e.is_regular_file()) files.push_back(e.path().filename().string());
        }
        std::sort(files.begin(), files.end());
        if (files.empty()) return "Error: no files in " + root.string();
        std::string out = root.string() + "\n";
        for (auto& n : files) out += "  " + n + "\n";
        return out;
    }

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