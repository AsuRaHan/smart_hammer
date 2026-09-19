#include "Systems/Tools/DeleteDirTool.h"

#include <filesystem>
#include <string>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string DeleteDirTool::getName() const { return "delete_file"; }

std::string DeleteDirTool::getDescription() const {
    return "Удаляет файл или папку (рекурсивно) проекта. Работает только внутри "
           "корня — путь выше корня (../...) запрещён. Удаление неатомарно: при "
           "сбое файл остаётся на месте. type='file' — только файл (папка → ошибка), "
           "type='dir' — только папка (файл → ошибка), type='any' — файл ИЛИ папка, "
           "папку удаляет рекурсивно. Возвращает OK и удалённый путь.";
}

nlohmann::json DeleteDirTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {
                {"type", "string"},
                {"description", "Относительный путь к файлу или папке относительно корня проекта."}
            }},
            {"target", {
                {"type", "string"},
                {"description", "Что удалять: 'file' — только файл, 'dir' — только папка, 'any' — файл или папка."},
                {"enum", {"file", "dir", "any"}}   // ← фигурные
            }}
        }},
        {"required", nlohmann::json::array({"path", "type"})}
    };
}

std::string DeleteDirTool::execute(const nlohmann::json& args) const {
    const std::string path       = args.value("path", "");
    const std::string what       = args.value("type", "any");
    if (path.empty() || what.empty())
        return "Error: 'path' and 'type' are required";

    const std::string want = what;
    if (want != "file" && want != "dir" && want != "any")
        return "Error: 'type' must be one of: file, dir, any";

    const std::filesystem::path root = std::filesystem::current_path();
    const std::filesystem::path abs  = (root / path).lexically_normal();

    // Путь должен оставаться внутри корня (аналогично другим тулам).
    const std::filesystem::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..")
        return "Error: path escapes the project root: '" + path + "'";

    std::error_code ec;
    bool isDir = std::filesystem::is_directory(abs, ec);
    bool exists = !ec && std::filesystem::exists(abs, ec);

    if (!exists)
        return "Error: no such file or directory: " + abs.string();

    // Тип запрашиваемого объекта должен совпадать с типом на диске.
    if (want == "file" && isDir)
        return "Error: '" + path + "' is a directory, but 'type' is 'file'";
    if (want == "dir" && !isDir)
        return "Error: '" + path + "' is a file, but 'type' is 'dir'";

    if (isDir) {
        // Папка — только reкурсивно (remove_all), иначе рекурсия не пройдёт.
        std::error_code ec2;
        std::filesystem::remove_all(abs, ec2);
        if (ec2)
            return "Error: failed to remove directory: " + abs.string()
                 + " (" + ec.message() + ")";
    } else {
        std::error_code ec;
        std::filesystem::remove(abs, ec);
        if (ec)
            return "Error: failed to remove file: " + abs.string()
                 + " (" + ec.message() + ")";
    }

    return "OK: deleted " + abs.string();
}

} // namespace SHam::Systems
