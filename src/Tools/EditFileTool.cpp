#include "Tools/EditFileTool.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

namespace fs = std::filesystem;

namespace {

// Приводит CRLF/CR → LF. Нужен, чтобы искать old_string независимо от
// того, как модель воспроизвела переводы строк.
std::string NormalizeEol(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') continue; // \r\n → \n
            out += '\n';                                         // голый \r → \n
        } else {
            out += s[i];
        }
    }
    return out;
}

// Восстанавливает \r\n на месте \n, если исходный файл был CRLF.
std::string ApplyEol(const std::string& s, bool crlf) {
    if (!crlf) return s;
    std::string out;
    out.reserve(s.size() + s.size() / 16);
    for (char c : s) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

// Escape для диагностики: невидимые символы превращаем в \r,\n,\t и т.п.
std::string Visible(const std::string& s, std::size_t head = 60) {
    std::string out;
    out.reserve(head * 2);
    std::size_t n = std::min(head, s.size());
    for (std::size_t i = 0; i < n; ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
            case '\r': out += "\\r"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\0': out += "\\0"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\x%02X", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    if (s.size() > n) out += "...";
    return out;
}

int CountOccurrences(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return 0;
    int n = 0;
    for (std::size_t p = hay.find(needle); p != std::string::npos;
         p = hay.find(needle, p + needle.size()))
        ++n;
    return n;
}

} // namespace

std::string EditFileTool::getName() const { return "edit_file"; }

std::string EditFileTool::getDescription() const {
    return
        "Точечно правит текстовый файл проекта: находит точное вхождение "
        "old_string и заменяет его на new_string. Файл должен существовать.\n"
        "\n"
        "САМОДОСТАТОЧНЫЙ ИНСТРУМЕНТ — НЕ НУЖНЫ shell, sed, python, awk:\n"
        "  - Сам определяет CRLF vs LF в файле.\n"
        "  - Сам нормализует старый фрагмент к EOL файла (если ты скопировал "
        "его с \\n, а в файле \\r\\n — совпадение всё равно сработает).\n"
        "  - Сам восстанавливает исходный EOL после правки.\n"
        "  - Работает с любыми отступами, табами, юникодом, UTF-8.\n"
        "  ЗАПРЕЩЕНО использовать run_command (sed/awk/python/perl) для "
        "правки файлов — это не нужно и почти всегда ломает кодировку/EOL. "
        "Если edit_file вернул ошибку — читай её подсказку и правь параметры, "
        "а НЕ изобретай обходные пути через shell.\n"
        "\n"
        "ПРАВИЛА:\n"
        "  1. old_string обязан быть УНИКАЛЬНЫМ в файле. Если совпадений "
        "больше одного — расширь контекст (добавь соседние строки) или "
        "укажи replace_all=true.\n"
        "  2. Пустой new_string удаляет фрагмент.\n"
        "  3. Перед правкой рекомендуется прочитать файл через read_file "
        "и скопировать фрагмент точно — включая отступы и пустые строки.\n"
        "  4. Если инструмент пишет 'old_string not found' — НЕ переходи на "
        "shell. Просто перечитай файл через read_file и скопируй фрагмент "
        "заново. В 99% случаев ошибка была в одной букве или отступе.\n"
        "\n"
        "ВОЗВРАЩАЕТ: 'OK: N replacement(s)' или 'Error: <причина>'.";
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

    if (path.empty())       return "Error: 'path' is required";
    if (old_string.empty()) return "Error: 'old_string' must not be empty";

    const fs::path root = fs::current_path();
    const fs::path abs  = (root / path).lexically_normal();

    const fs::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..")
        return "Error: path escapes the project root: '" + path + "'";

    std::error_code ec;
    if (!fs::is_regular_file(abs, ec))
        return "Error: not a regular file: " + abs.string();

    std::string content;
    {
        std::ifstream in(abs, std::ios::binary);
        if (!in) return "Error: cannot open file: " + abs.string();
        std::ostringstream ss;
        ss << in.rdbuf();
        content = ss.str();
    }

    // --- Определяем, был ли файл CRLF, и работаем в LF-пространстве. ---
    const bool fileIsCrlf = content.find("\r\n") != std::string::npos;
    const std::string contentLF = fileIsCrlf ? NormalizeEol(content) : content;
    const std::string oldLF     = NormalizeEol(old_string);

    // --- Сначала пробуем точное совпадение (как раньше). ---
    std::size_t count = 0;
    bool usedNormalized = false;
    std::string haystack = content;
    std::string needle   = old_string;

    {
        for (std::size_t p = haystack.find(needle); p != std::string::npos;
             p = haystack.find(needle, p + needle.size()))
            ++count;
    }

    // --- Если не нашли — пробуем в LF-варианте. ---
    if (count == 0 && (fileIsCrlf || oldLF != old_string)) {
        std::size_t c2 = 0;
        for (std::size_t p = contentLF.find(oldLF); p != std::string::npos;
             p = contentLF.find(oldLF, p + oldLF.size()))
            ++c2;
        if (c2 > 0) {
            count = c2;
            haystack = contentLF;
            needle   = oldLF;
            usedNormalized = true;
            SPDLOG_INFO("[EditFileTool] '{}': exact match failed, "
                        "matched after EOL normalization ({} hit(s))",
                        path, count);
        }
    }

    if (count == 0) {
        // --- Диагностика: чем именно old_string не похож на файл. ---
        // Первая строка old_string часто встречается — тогда дело в хвосте.
        std::string firstLine = oldLF.substr(0, oldLF.find('\n'));
        int firstLineHits = CountOccurrences(contentLF, firstLine);

        SPDLOG_WARN("[EditFileTool] '{}': old_string not found. "
                    "file_crlf={} old_len={} first_line_hits={} "
                    "old_head='{}' old_tail='{}'",
                    path, fileIsCrlf, old_string.size(), firstLineHits,
                    Visible(old_string, 80),
                    Visible(old_string.size() > 80
                                ? old_string.substr(old_string.size() - 80)
                                : std::string{}));

        std::string msg = "Error: 'old_string' not found in " + path;
        msg += ". hint: file_crlf=" + std::string(fileIsCrlf ? "true" : "false");
        msg += ", old_string_len=" + std::to_string(old_string.size());
        msg += ", first_line_hits=" + std::to_string(firstLineHits);
        if (firstLineHits > 0) {
            msg += ". The first line DOES occur in the file — "
                   "check leading indentation (spaces/tabs; top-level functions/templates have 0 spaces) "
                   "or trailing whitespace in old_string. Re-read the file with "
                   "read_file and copy the exact fragment.";
        } else {
            msg += ". The first line does not occur either — "
                   "old_string likely does not match the file content at all. "
                   "Re-read the file with read_file first.";
        }
        return msg;
    }

    if (count > 1 && !replace_all)
        return "Error: 'old_string' matches " + std::to_string(count) +
               " times in " + path + "; make it unique or set replace_all=true";

    // --- Заменяем в том пространстве, где нашли. ---
    std::size_t made = 0;
    std::string result;
    result.reserve(haystack.size() + new_string.size());
    std::size_t cursor = 0;
    while (true) {
        std::size_t pos = haystack.find(needle, cursor);
        if (pos == std::string::npos) {
            result.append(haystack, cursor, std::string::npos);
            break;
        }
        result.append(haystack, cursor, pos - cursor);
        result.append(new_string);
        cursor = pos + needle.size();
        ++made;
        if (!replace_all) {
            result.append(haystack, cursor, std::string::npos);
            break;
        }
    }

    // --- Если работали в LF — возвращаем CRLF, как было в исходнике. ---
    if (usedNormalized && fileIsCrlf) {
        result = ApplyEol(result, /*crlf=*/true);
    }

    const fs::path tmp = abs.string() + ".tmp_edit";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return "Error: cannot write temp file: " + tmp.string();
        out.write(result.data(), static_cast<std::streamsize>(result.size()));
        if (!out) {
            out.close();
            std::error_code rmec;
            fs::remove(tmp, rmec);
            return "Error: failed writing to " + tmp.string();
        }
    }

    fs::rename(tmp, abs, ec);
    if (ec) {
        const std::error_code renameErr = ec;
        std::error_code rmec;
        fs::remove(tmp, rmec);
        return "Error: failed to replace file: " + abs.string()
             + " (" + renameErr.message() + ")";
    }

    return "OK: " + std::to_string(made) + " replacement(s) in " + path;
}

} // namespace SHam::Systems