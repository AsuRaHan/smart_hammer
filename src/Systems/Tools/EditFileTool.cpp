#include "Systems/Tools/EditFileTool.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace SHam::Systems {

namespace fs = std::filesystem;

std::string EditFileTool::getName() const { return "edit_file"; }

std::string EditFileTool::getDescription() const {
    return "Точечно правит текстовый файл проекта: находит в нём точное вхождение "
           "old_string и заменяет его на new_string. Файл должен существовать. "
           "old_string обязан быть уникальным в файле (иначе укажи replace_all=true "
           "или расширь контекст, чтобы совпадение стало единственным). "
           "Пустой new_string удаляет фрагмент. Возвращает число произведённых замен.";
}

nlohmann::json EditFileTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {
                {"type", "string"},
                {"description", "Относительный путь от корня проекта."}
            }},
            {"old_string", {
                {"type", "string"},
                {"description", "Точный фрагмент для замены (включая отступы)."}
            }},
            {"new_string", {
                {"type", "string"},
                {"description", "Чем заменить. Пустая строка — удалить."}
            }},
            {"replace_all", {
                {"type", "boolean"},
                {"description", "Заменить все вхождения. По умолчанию false."}
            }}
        }},
        {"required", nlohmann::json::array({"path", "old_string", "new_string"})}
    };
}

std::string EditFileTool::execute(const nlohmann::json& args) const {
    const std::string path       = args.value("path", "");
    const std::string old_string = args.value("old_string", "");
    const std::string new_string = args.value("new_string", "");
    const bool replace_all       = args.value("replace_all", false);

    if (path.empty())
        return "Error: 'path' is required";
    if (old_string.empty())
        return "Error: 'old_string' must not be empty";

    const fs::path root = fs::current_path();
    const fs::path abs  = (root / path).lexically_normal();

    const fs::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..")
        return "Error: path escapes the project root: '" + path + "'";

    std::error_code ec;
    if (!fs::is_regular_file(abs, ec))
        return "Error: not a regular file: " + abs.string();

    // --- Читаем целиком в отдельной области видимости: ifstream должен быть
    //     закрыт ДО fs::rename. На Windows открытый handle без FILE_SHARE_DELETE
    //     не даёт переименовать файл поверх — иначе rename вернёт
    //     ERROR_SHARING_VIOLATION ("failed to replace file"). ---
    std::string content;
    {
        std::ifstream in(abs, std::ios::binary);
        if (!in)
            return "Error: cannot open file: " + abs.string();
        std::ostringstream ss;
        ss << in.rdbuf();
        content = ss.str();
    }   // ← in закрывается здесь

    // --- Считаем вхождения. ---
    std::size_t count = 0;
    for (std::size_t pos = content.find(old_string); pos != std::string::npos;
         pos = content.find(old_string, pos + old_string.size()))
        ++count;

    if (count == 0)
        return "Error: 'old_string' not found in " + path;
    if (count > 1 && !replace_all)
        return "Error: 'old_string' matches " + std::to_string(count) +
               " times in " + path + "; make it unique or set replace_all=true";

    // --- Заменяем. ---
    std::size_t made = 0;
    std::string result;
    result.reserve(content.size() + new_string.size());
    std::size_t cursor = 0;
    while (true) {
        std::size_t pos = content.find(old_string, cursor);
        if (pos == std::string::npos) {
            result.append(content, cursor, std::string::npos);
            break;
        }
        result.append(content, cursor, pos - cursor);
        result.append(new_string);
        cursor = pos + old_string.size();
        ++made;
        if (!replace_all) {
            result.append(content, cursor, std::string::npos);
            break;
        }
    }

    // --- Пишем атомарно: temp рядом + rename. ---
    const fs::path tmp = abs.string() + ".tmp_edit";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return "Error: cannot write temp file: " + tmp.string();
        out.write(result.data(), static_cast<std::streamsize>(result.size()));
        if (!out) {
            out.close();
            std::error_code rmec;
            fs::remove(tmp, rmec);
            return "Error: failed writing to " + tmp.string();
        }
    }   // ← out закрывается здесь

    fs::rename(tmp, abs, ec);
    if (ec) {
        // Снимок ошибки rename: remove(tmp) ниже затрёт ec.
        const std::error_code renameErr = ec;
        std::error_code rmec;
        fs::remove(tmp, rmec);
        return "Error: failed to replace file: " + abs.string()
             + " (" + renameErr.message() + ")";
    }

    return "OK: " + std::to_string(made) + " replacement(s) in " + path;
}

} // namespace SHam::Systems