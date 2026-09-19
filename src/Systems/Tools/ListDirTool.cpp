#include "Systems/Tools/ListDirTool.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <utility>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string ListDirTool::getName() const { return "list_dir"; }

std::string ListDirTool::getDescription() const {
    return "Одноразовый инструмент для просмотра содержимого директории проекта. "
           "С ИНСТРУКЦИЯМИ РАБОТЫ:\n"
           "1) ОБЯЗАТЕЛЬНО передай путь параметра path — имя папки относительно корня. "
           "Примеры вызова: {\"path\": \"web\"}, {\"path\": \"src\"}, {\"path\": \"src/Systems\"}. "
           "Путь ОБЯЗАТЕЛЕН — пустой объект {} = ОШИБКА (для просмотра корня отправляй path='.').\n"
           "2) Если путь ведёт выше корня (например \"..\"), вернётся ошибка.\n"
           "3) Формат ответа:\n"
           "   <путь>/\n"
           "     [d] имя_папки\n"
           "     [f] имя_файла\n"
           "   ... (имена отсортированы по алфавиту)\n"
           "   Всего: N записей.\n"
           "«[d]» — это директория, «[f]» — файл. "
           "Если папки пустой или её нет — вернётся ошибка, а не список.";
}

nlohmann::json ListDirTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {
                {"type", "string"},
                {"description", "Путь к папке относительно корня проекта. Например: \"web\", \"src\" или \"src/Systems\"."}
            }}
        }},
        {"required", nlohmann::json::array({"path"})}
    };
}

std::string ListDirTool::execute(const nlohmann::json& args) const {
    spdlog::info("[ListDirTool] вызов: args={}", args.dump());

    // --- Проверка 1: аргументы должны быть объектом. ---
    if (!args.is_object()) {
        spdlog::warn("[ListDirTool] args не объект");
        return "Error: arguments must be an object.";
    }

    // --- Проверка 2: path ОБЯЗАТЕЛЕН. Корень — явно задаётся через path='.'. Пустой объект {} = ОШИБКА. ---
    std::string path = "";
    if (args.is_object() && args.contains("path") && args.at("path").is_string()) {
        path = args.at("path").get<std::string>();
    }
    if (path.empty()) {
        return "Error: path is required, use path='.' to list root";
    }

    const std::filesystem::path root = std::filesystem::current_path();
    const std::filesystem::path abs  = (root / path).lexically_normal();

    // --- Проверка 3: путь должен оставаться внутри корня. ---
    // abs.lexically_relative(root) — путь ОТ root К abs. Если он начинается
    // с "..", значит abs уходит выше root.
    const std::filesystem::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..") {
        spdlog::warn("[ListDirTool] path выходит за корень: '{}'", path);
        return "Error: path escapes the project root: '" + path + "'";
    }

    // --- Проверка 4: путь должен быть существующей директорией. ---
    std::error_code ec;
    if (!std::filesystem::is_directory(abs, ec)) {
        spdlog::warn("[ListDirTool] не существует или не директория: '{}'", path);
        return "Error: not a directory: " + abs.string();
    }

    // --- Сборка содержимого. ---
    std::vector<std::pair<std::string, bool>> entries;
    std::filesystem::directory_iterator dir(abs, ec);
    std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator it = dir; it != end; ++it) {
        std::error_code tec;
        const bool isDir = it->is_directory(tec);
        entries.emplace_back(it->path().filename().string(), isDir);
    }
    std::sort(entries.begin(), entries.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    // --- Форматирование ответа. ---
    std::string out = path + "/\n";
    for (const auto& [name, isDir] : entries) {
        out.append("  [");
        out.push_back(isDir ? 'd' : 'f');
        out.append("] ");
        out.append(name);
        out.push_back('\n');
    }
    if (entries.empty())
        out.append("(пусто)\n");

    char num[32];
    std::snprintf(num, sizeof(num), "Всего: %zu записей.\n", entries.size());
    out += num;

    spdlog::info("[ListDirTool] ok: path='{}' entries={}", path, entries.size());
    return out;
}

} // namespace SHam::Systems
