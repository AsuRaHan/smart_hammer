#include "Tools/WriteFileTool.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string WriteFileTool::getName() const { return "write_file"; }

std::string WriteFileTool::getDescription() const {
    return "Пишет (перезаписывает) текстовый файл в корень проекта.\n"
           "ВНИМАНИЕ: Если файл большой (больше 50-70 строк), НЕ ПЫТАЙСЯ записать его за один раз! "
           "Модель может обрезать JSON, и ты получишь ошибку парсинга.\n"
           "Для больших файлов делай так:\n"
           "1. Создай файл через write_file.\n"
           "2. Наполняй его по частям через edit_file (заменяя пустую строку или добавляя куски).\n"
           "Это гарантирует, что твой ответ не будет обрезан лимитом токенов.";
}

nlohmann::json WriteFileTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {
                {"type", "string"},
                {"description", "Путь относительно корня"}
            }},
            {"content", {
                {"type", "string"},
                {"description", "Содержимое файла"}
            }}
        }},
        {"required", nlohmann::json::array({"path", "content"})}
    };
}

std::string WriteFileTool::execute(const nlohmann::json& args) const {
    std::string path    = args.value("path", "");
    std::string content = args.value("content", "");
    if (path.empty()) return "Error: empty path";

    const std::filesystem::path root = std::filesystem::current_path();
    const std::filesystem::path abs  = (root / path).lexically_normal();

    // Та же проверка, что и в EditFileTool / ListDirTool: путь внутри корня,
    // любая глубина разрешена, ".." наружу — нет.
    const std::filesystem::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..")
        return "Error: path escapes the project root: '" + path + "'";

    std::error_code ec;
    if (abs.has_parent_path()) {
        std::filesystem::create_directories(abs.parent_path(), ec);
        if (ec) return "Error: cannot create dirs for " + abs.string()
                     + " (" + ec.message() + ")";
    }

    std::ofstream f(abs, std::ios::binary | std::ios::trunc);
    if (!f) return "Error: cannot write " + abs.string();
    f << content;
    return "OK: wrote " + abs.string() + " (" + std::to_string(content.size()) + " bytes)";
}

}