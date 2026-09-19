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
    return "Читает содержимое текстового файла по относительному пути. ПАРАМЕТР 'path' ОБЯЗАТЕЛЕН — относительный путь к файлу от корня, например: {\"path\": \"src/Config.cpp\"}. Отправляй Валидный JSON-объект с параметрами. Пустой объект {} или отсутствующий path — ОШИБКА, а не листинг корня. Ответ: содержимое файла.";
}

nlohmann::json ReadFileTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {
                {"type", "string"},
                {"description", "ОБЯЗАТЕЛЬНЫЙ относительный путь к файлу от корня, например: \"src/main.cpp\"."}
            }}
        }},
        {"required", nlohmann::json::array({"path"})}
    };
}

std::string ReadFileTool::execute(const nlohmann::json& args) const {
    std::string path = "";
    if (args.is_object() && args.contains("path") && args.at("path").is_string()) {
        path = args.at("path").get<std::string>();
    }
    if (path.empty()) {
        return "Error: 'path' is required (send a filename, e.g. {\"path\": \"src/main.cpp\"})";
    }

    const std::filesystem::path root = std::filesystem::current_path();
    const std::filesystem::path abs  = (root / path).lexically_normal();

    // Путь должен оставаться внутри корня: разрешаем любую вложенность,
    // запрещаем только выход наверх через "..".
    const std::filesystem::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..")
        return "Error: path escapes the project root: '" + path + "'";

    std::error_code ec;
    if (!std::filesystem::is_regular_file(abs, ec))
        return "Error: not a file: " + abs.string();

    std::ifstream f(abs, std::ios::binary);
    if (!f) return "Error: cannot open " + abs.string();
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}
