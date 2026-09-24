#include "Tools/ReadFileTool.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

namespace {

// Оставляет валидные UTF-8-последовательности, невалидные байты заменяет на '?'.
std::string SanitizeUtf8(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    std::size_t i = 0, n = in.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        std::size_t len = 0;
        if      (c < 0x80)                len = 1;
        else if ((c & 0xE0) == 0xC0)      len = 2;
        else if ((c & 0xF0) == 0xE0)      len = 3;
        else if ((c & 0xF8) == 0xF0)      len = 4;
        else { out.push_back('?'); ++i; continue; }

        if (i + len > n) { out.push_back('?'); ++i; continue; }

        bool ok = true;
        for (std::size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(in[i + k]) & 0xC0) != 0x80) { ok = false; break; }
        }
        if (!ok) { out.push_back('?'); ++i; continue; }

        out.append(in, i, len);
        i += len;
    }
    return out;
}

} // namespace

namespace SHam::Systems {

std::string ReadFileTool::getName() const { return "read_file"; }

std::string ReadFileTool::getDescription() const {
    return "Читает текстовый файл проекта. Параметр 'path' обязателен — "
           "относительный путь от корня, например {\"path\": \"src/main.cpp\"}.\n"
           "Можно читать весь файл или диапазон строк:\n"
           "  - start_line (1-based, по умолчанию 1)\n"
           "  - end_line   (включительно; по умолчанию start_line + 199)\n"
           "Формат ответа:\n"
           "  <путь> (lines X-Y of Z):\n"
           "  NNN | содержимое строки\n"
           "  ...\n"
           "  ... (K more line(s); use start_line=Y+1 to continue)\n"
           "Числа слева — номера строк, они НЕ являются частью файла.\n"
           "ВАЖНО: результат ограничен по размеру (~16 КБ) и по строкам (окно 200 строк). "
           "Если видишь в конце подсказку 'use start_line=Y+1 to continue' — "
           "вызови read_file ещё раз с этим start_line, чтобы получить следующую порцию. "
           "Не запрашивай весь файл сразу — сначала прочитай шапку/начало, потом нужные места.";
}

nlohmann::json ReadFileTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"path", {
                {"type", "string"},
                {"description", "Относительный путь к файлу от корня проекта, например \"src/main.cpp\"."}
            }},
            {"start_line", {
                {"type", "integer"},
                {"description", "Первая строка диапазона, 1-based. По умолчанию 1."}
            }},
            {"end_line", {
                {"type", "integer"},
                {"description", "Последняя строка диапазона, включительно. По умолчанию start_line + 199."}
            }}
        }},
        {"required", nlohmann::json::array({"path"})}
    };
}

std::string ReadFileTool::execute(const nlohmann::json& args) const {
    // --- path ---
    std::string path;
    if (args.is_object() && args.contains("path") && args.at("path").is_string())
        path = args.at("path").get<std::string>();
    if (path.empty())
        return "Error: 'path' is required (send a filename, e.g. {\"path\": \"src/main.cpp\"})";

    // --- диапазон (опционально) ---
    int startLine = 1;
    int endLine   = 0;   // 0 = не задан → применим дефолтное окно
    if (args.is_object()) {
        if (args.contains("start_line") && args.at("start_line").is_number_integer())
            startLine = args.at("start_line").get<int>();
        if (args.contains("end_line") && args.at("end_line").is_number_integer())
            endLine = args.at("end_line").get<int>();
    }
    if (startLine < 1) startLine = 1;

    // --- проверки пути ---
    const std::filesystem::path root = std::filesystem::current_path();
    const std::filesystem::path abs  = (root / path).lexically_normal();

    const std::filesystem::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..")
        return "Error: path escapes the project root: '" + path + "'";

    std::error_code ec;
    if (!std::filesystem::is_regular_file(abs, ec))
        return "Error: not a file: " + abs.string();

    std::ifstream f(abs, std::ios::binary);
    if (!f) return "Error: cannot open " + abs.string();

    // --- проход 1: общее число строк ---
    int totalLines = 0;
    {
        std::string line;
        while (std::getline(f, line)) ++totalLines;
        f.clear();
        f.seekg(0);
    }

    if (totalLines == 0)
        return path + " (empty file)";

    if (startLine > totalLines) {
        return "Error: start_line=" + std::to_string(startLine)
             + " > total lines=" + std::to_string(totalLines)
             + " in " + path;
    }

    // --- окно по строкам ---
    constexpr int kDefaultWindow = 200;   // если end_line не задан
    constexpr int kMaxWindow     = 2000;  // жёсткий предел на один вызов
    if (endLine <= 0 || endLine < startLine)
        endLine = startLine + kDefaultWindow - 1;
    if (endLine - startLine + 1 > kMaxWindow)
        endLine = startLine + kMaxWindow - 1;
    if (endLine > totalLines) endLine = totalLines;

    // --- байтовый лимит ---
    // Одна гигантская строка (minified JSON, base64, лог) может весить сотни КБ.
    // Ограничиваем результат, чтобы не пробить контекст модели.
    constexpr std::size_t kMaxBytes = 16 * 1024;   // ~16 КБ на один вызов

    // Ширина поля для выравнивания номеров (по totalLines, чтобы шапка была стабильна).
    int width = 1;
    for (int n = totalLines; n >= 10; n /= 10) ++width;

    // --- проход 2: читаем строки в буфер, следим за байтами ---
    std::vector<std::string> lines;
    lines.reserve(static_cast<std::size_t>(endLine - startLine + 1));

    std::size_t bodyBytes  = 0;
    int         actualEnd  = startLine - 1;
    bool        byteLimit  = false;

    int n = 0;
    std::string raw;
    while (std::getline(f, raw)) {
        ++n;
        if (n < startLine) continue;
        if (n > endLine) break;

        if (!raw.empty() && raw.back() == '\r') raw.pop_back();  // CRLF
        std::string sanitized = SanitizeUtf8(raw);

        // Прикидываем размер строки в выводе: номер + " | " + текст + '\n'.
        const std::size_t lineCost =
            static_cast<std::size_t>(width) + 3 + sanitized.size() + 1;

        if (!lines.empty() && bodyBytes + lineCost > kMaxBytes) {
            byteLimit = true;
            break;
        }

        lines.push_back(std::move(sanitized));
        bodyBytes += lineCost;
        actualEnd  = n;
    }

    if (lines.empty()) {
        return "Error: line " + std::to_string(startLine)
             + " exceeds byte limit " + std::to_string(kMaxBytes)
             + " in " + path + " (single line too long)";
    }

    // --- формируем финальный вывод ---
    std::ostringstream out;
    out << path << " (lines " << startLine << "-" << actualEnd
        << " of " << totalLines << "):\n";

    int cur = startLine;
    for (const auto& s : lines) {
        out << std::setw(width) << cur << " | " << s << '\n';
        ++cur;
    }

    const bool hasMore = (actualEnd < totalLines);
    if (hasMore) {
        out << "... (" << (totalLines - actualEnd) << " more line(s); "
            << "use start_line=" << (actualEnd + 1) << " to continue)\n";
    }
    if (byteLimit) {
        out << "   [Note: byte limit " << kMaxBytes
            << " reached before end_line=" << endLine
            << ". Continue with start_line=" << (actualEnd + 1) << ".]\n";
    }

    return out.str();
}

} // namespace SHam::Systems