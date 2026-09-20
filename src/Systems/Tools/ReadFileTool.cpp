#include "Systems/Tools/ReadFileTool.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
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
           "  - end_line   (включительно; по умолчанию start_line + 199, окно в 200 строк)\n"
           "Формат ответа:\n"
           "  <путь> (lines X-Y of Z):\n"
           "  NNN | содержимое строки\n"
           "  ...\n"
           "  ... (K more line(s); use start_line=Y+1 to continue)\n"
           "Числа слева — номера строк, они НЕ являются частью файла.\n"
           "Если файл большой, ответ обрезается, а в конце подсказка, "
           "с какой строки продолжить. Не запрашивай весь файл сразу — "
           "сначала прочитай шапку/начало, потом нужные места.";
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

    // --- проверки пути (как раньше) ---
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

    // --- окно ---
    constexpr int kDefaultWindow = 200;   // если end_line не задан
    constexpr int kMaxWindow     = 2000;  // жёсткий предел на один вызов
    if (endLine <= 0 || endLine < startLine)
        endLine = startLine + kDefaultWindow - 1;
    if (endLine - startLine + 1 > kMaxWindow)
        endLine = startLine + kMaxWindow - 1;
    if (endLine > totalLines) endLine = totalLines;

    // --- проход 2: извлекаем окно с номерами строк ---
    std::ostringstream out;
    out << path << " (lines " << startLine << "-" << endLine
        << " of " << totalLines << "):\n";

    // Ширина поля для выравнивания номеров.
    int width = 1;
    for (int n = endLine; n >= 10; n /= 10) ++width;

    int n = 0;
    std::string line;
    while (std::getline(f, line)) {
        ++n;
        if (n < startLine) continue;
        if (n > endLine) break;
        if (!line.empty() && line.back() == '\r') line.pop_back();  // CRLF
        // out << std::setw(width) << n << " | " << line << '\n';
        out << std::setw(width) << n << " | " << SanitizeUtf8(line) << '\n';
    }

    if (endLine < totalLines) {
        out << "... (" << (totalLines - endLine) << " more line(s); "
            << "use start_line=" << (endLine + 1) << " to continue)\n";
    }

    return out.str();
}

} // namespace SHam::Systems