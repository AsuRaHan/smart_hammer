#include "Tools/FileGlobSearchTool.h"

#include <algorithm>
#include <filesystem>
#include <regex>
#include <sstream>
#include <vector>

#include <spdlog/spdlog.h>

namespace fs = std::filesystem;

namespace SHam::Systems {

// Пропускаем тяжёлые и служебные каталоги.
bool IsSkippedDir(const std::string& name) {
    static const char* kSkip[] = {
        ".git", ".svn", ".hg", ".vs", ".vscode", ".idea",
        "node_modules", "build", "Build", "out", "Out",
        "bin", "Bin", "obj", "Obj", "Debug", "Release",
        "x64", "x86", "dist", "target", ".cache",
        "__pycache__", ".venv", "venv", "data"
    };
    for (const char* s : kSkip) if (name == s) return true;
    return false;
}

std::string FileGlobSearchTool::getName() const { return "file_glob_search"; }

std::string FileGlobSearchTool::getDescription() const {
    return "Ищет файлы в директории проекта, используя glob-паттерн "
           "(например, '*.cpp', 'src/*Tool.h'). Возвращает список совпадающих путей к файлам.\n"
           "Поиск рекурсивный — от корня проекта. '*' совпадает с любым числом символов, "
           "'?' — ровно с одним символом. По умолчанию сопоставление ведётся по полному относительному пути "
           "(с учётом всех папок), поэтому '*.cpp' находит cpp в любой вложенности.";
}

nlohmann::json FileGlobSearchTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"pattern", {
                {"type", "string"},
                {"description", "Glob-паттерн для поиска. Используйте '*' как wildcard для любых символов и '?' для одного символа."}
            }}
        }},
        {"required", {"pattern"}}
    };
}

std::string FileGlobSearchTool::globToRegex(const std::string& glob) {
    std::string out;
    out.reserve(glob.size());
    for (char c : glob) {
        switch (c) {
            case '*':  out += ".*"; break;
            case '?':  out += '.';  break;
            case '.':  out += "\\."; break;
            case '\\': out += "\\\\"; break;
            // Экранируем остальные специальные символы regex
            case '^': case '$': case '|': case '(': case ')':
            case '[': case ']': case '{': case '}': case '+':
                out += '\\';
                out += c;
                break;
            default:   out += c;   break;
        }
    }
    return out;
}

std::string FileGlobSearchTool::execute(const nlohmann::json& args) const {
    if (!args.contains("pattern") || !args.at("pattern").is_string())
        return R"({"error":"Отсутствует обязательный аргумент 'pattern'."})";
    std::string pattern = args.at("pattern").get<std::string>();
    if (pattern.empty())
        return R"({"error":"Неверный glob-паттерн: пустая строка."})";

    SPDLOG_INFO("file_glob_search: pattern='{}'", pattern);

    // Без (?s) — он не нужен для путей и ломает некоторые реализации std::regex.
    std::string regex_body = globToRegex(pattern);

    try {
        std::regex file_regex(regex_body);  // ECMAScript, без якорей
        const std::filesystem::path root = std::filesystem::current_path();

        SPDLOG_INFO("file_glob_search: root='{}' regex='{}'",
                    root.string(), regex_body);

        std::vector<std::string> found;
        fs::recursive_directory_iterator it(
            root, fs::directory_options::skip_permission_denied);
        fs::recursive_directory_iterator end;
        std::error_code ec;

        while (it != end) {
            const fs::path p = it->path();

            // Пропускаем тяжёлые и служебные каталоги (как в GrepTool).
            if (IsSkippedDir(p.filename().string())) {
                it.disable_recursion_pending();
                it.increment(ec);
                ec.clear();
                continue;
            }

            if (it->is_directory(ec)) {
                it.increment(ec);
                if (ec) continue;
                continue;
            }

            if (it->is_regular_file(ec)) {
                std::string rel = p.lexically_relative(root).generic_string();
                if (std::regex_match(rel, file_regex)) {
                    found.push_back(std::move(rel));
                }
            }

            it.increment(ec);
            ec.clear();
        }

        if (found.empty()) {
            nlohmann::json j;
            j["result"] = "Не найдено файлов по паттерну '" + pattern + ".";
            return j.dump();
        }

        std::sort(found.begin(), found.end());
        found.erase(std::unique(found.begin(), found.end()), found.end());

        std::ostringstream out;
        out << "Найдено " << found.size() << " файлов по паттерну '"
            << pattern << "':\n";
        for (const auto& f : found) out << "- " << f << "\n";
        return out.str();
    } catch (const std::regex_error& e) {
        SPDLOG_ERROR("file_glob_search: regex error: {}", e.what());
        nlohmann::json j;
        j["error"] = std::string("Неверный glob-паттерн: ") + e.what();
        return j.dump();
    } catch (const fs::filesystem_error& e) {
        SPDLOG_ERROR("file_glob_search: fs error: {}", e.what());
        nlohmann::json j;
        j["error"] = std::string("Ошибка поиска файлов: ") + e.what();
        return j.dump();
    }
}

} // namespace SHam::Systems
