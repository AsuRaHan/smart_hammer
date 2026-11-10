#include "Tools/GrepTool.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxFileSizeBytes = 5 * 1024 * 1024;   // пропускаем файлы >5 МБ
constexpr std::size_t kMaxLineBytes     = 500;                // обрезаем гигантские строки
constexpr std::size_t kMaxOutputBytes   = 16 * 1024;          // ~16 КБ на весь ответ
constexpr std::size_t kMaxMatches       = 100;                // не больше 100 попаданий
constexpr std::size_t kMaxFiles         = 2000;               // не сканировать больше 2000 файлов
constexpr int         kMaxDepth         = 20;                 // ограничение глубины обхода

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

// Простая эвристика: считаем файл бинарным, если в первых 4 КБ есть NUL-байт.
bool LooksBinary(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return true;
    char buf[4096];
    f.read(buf, sizeof(buf));
    const std::streamsize got = f.gcount();
    for (std::streamsize i = 0; i < got; ++i)
        if (buf[i] == '\0') return true;
    return false;
}

// Экранирует regex-метасимволы, чтобы pattern искался как обычная подстрока.
std::string EscapeRegex(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (char c : s) {
        switch (c) {
            case '.' : case '^': case '$': case '|':
            case '(' : case ')': case '[': case ']':
            case '{' : case '}': case '*': case '+':
            case '?' : case '\\':
                out.push_back('\\'); out.push_back(c); break;
            default:
                out.push_back(c);
        }
    }
    return out;
}

std::string LowerAscii(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string TrimLongLine(const std::string& s) {
    if (s.size() <= kMaxLineBytes) return s;
    return s.substr(0, kMaxLineBytes) + " …";
}

// Универсальный матчер: literal (с escape) или regex.
struct Matcher {
    bool        regexMode     = false;
    bool        caseSensitive = false;
    std::string needle;        // для literal
    std::string needleLower;   // lowercase для ignore-case literal
    std::regex  re;
    bool        reValid = false;

    bool Match(const std::string& line, std::size_t& outPos, std::size_t& outLen) const {
        if (regexMode) {
            std::smatch m;
            if (std::regex_search(line, m, re)) {
                outPos = static_cast<std::size_t>(m.position());
                outLen = static_cast<std::size_t>(m.length());
                return true;
            }
            return false;
        }
        if (caseSensitive) {
            auto p = line.find(needle);
            if (p == std::string::npos) return false;
            outPos = p; outLen = needle.size();
            return true;
        }
        auto p = LowerAscii(line).find(needleLower);
        if (p == std::string::npos) return false;
        outPos = p; outLen = needle.size();
        return true;
    }
};

} // namespace

namespace SHam::Systems {

std::string GrepTool::getName() const { return "search_text"; }

std::string GrepTool::getDescription() const {
    return
        "Ищет текст (или regex) внутри файлов проекта. Аналог grep.\n"
        "Параметры:\n"
        "  - pattern (обязателен): что искать. По умолчанию — обычная подстрока.\n"
        "  - path (опционально, по умолчанию корень проекта): файл или каталог.\n"
        "  - file_glob (опционально): фильтр по имени файла, например \"*.cpp\", "
        "\"*.h\", \"CMakeLists.txt\".\n"
        "  - case_sensitive (bool, по умолчанию false): учитывать регистр.\n"
        "  - regex (bool, по умолчанию false): трактовать pattern как regex (ECMAScript).\n"
        "  - max_matches (int, по умолчанию 100): максимум найденных строк.\n"
        "Формат ответа:\n"
        "  <путь>:\n"
        "    <номер строки>: <текст строки>\n"
        "Пропускает .git, build, node_modules, obj, bin, Debug, Release и др.\n"
        "Пропускает бинарные файлы и файлы >5 МБ. Результат ограничен ~16 КБ / 100 совпадениями.\n"
        "НЕ используй для поиска файлов ПО ИМЕНИ — для этого есть file_glob_search.";
}

nlohmann::json GrepTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"pattern", {
                {"type", "string"},
                {"description", "Что искать: подстрока или regex (если regex=true)."}
            }},
            {"path", {
                {"type", "string"},
                {"description", "Файл или каталог относительно корня проекта. "
                                "По умолчанию \".\" — весь проект."}
            }},
            {"file_glob", {
                {"type", "string"},
                {"description", "Фильтр по имени файла, например \"*.cpp\" или \"CMakeLists.txt\"."}
            }},
            {"case_sensitive", {
                {"type", "boolean"},
                {"description", "Учитывать регистр. По умолчанию false."}
            }},
            {"regex", {
                {"type", "boolean"},
                {"description", "Считать pattern регулярным выражением (ECMAScript). "
                                "По умолчанию false — простая подстрока."}
            }},
            {"max_matches", {
                {"type", "integer"},
                {"description", "Максимум найденных строк (1..100). По умолчанию 100."}
            }}
        }},
        {"required", nlohmann::json::array({"pattern"})}
    };
}

std::string GrepTool::execute(const nlohmann::json& args) const {
    // --- pattern ---
    std::string pattern;
    if (args.is_object() && args.contains("pattern") && args.at("pattern").is_string())
        pattern = args.at("pattern").get<std::string>();
    if (pattern.empty())
        return "Error: 'pattern' is required (текст или regex для поиска)";

    // --- path ---
    std::string subPath = ".";
    if (args.is_object() && args.contains("path") && args.at("path").is_string())
        subPath = args.at("path").get<std::string>();
    if (subPath.empty()) subPath = ".";

    // --- file_glob ---
    std::string fileGlob;
    if (args.is_object() && args.contains("file_glob") && args.at("file_glob").is_string())
        fileGlob = args.at("file_glob").get<std::string>();

    // --- флаги ---
    bool caseSensitive = false;
    if (args.is_object() && args.contains("case_sensitive") && args.at("case_sensitive").is_boolean())
        caseSensitive = args.at("case_sensitive").get<bool>();

    bool regexMode = false;
    if (args.is_object() && args.contains("regex") && args.at("regex").is_boolean())
        regexMode = args.at("regex").get<bool>();

    std::size_t maxMatches = kMaxMatches;
    if (args.is_object() && args.contains("max_matches") && args.at("max_matches").is_number_integer()) {
        int v = args.at("max_matches").get<int>();
        if (v > 0) maxMatches = std::min<std::size_t>(static_cast<std::size_t>(v), kMaxMatches);
    }

    // --- защита от выхода за корень ---
    const fs::path root = fs::current_path();
    const fs::path abs  = (root / subPath).lexically_normal();

    const fs::path rel = abs.lexically_relative(root);
    if (!rel.empty() && *rel.begin() == "..")
        return "Error: path escapes the project root: '" + subPath + "'";

    std::error_code ec;
    if (!fs::exists(abs, ec))
        return "Error: path not found: " + abs.string();

    // --- готовим матчер ---
    Matcher matcher;
    matcher.regexMode     = regexMode;
    matcher.caseSensitive = caseSensitive;

    if (regexMode) {
        try {
            auto flags = std::regex::ECMAScript | std::regex::optimize;
            if (!caseSensitive) flags |= std::regex_constants::icase;
            matcher.re = std::regex(pattern, flags);
            matcher.reValid = true;
        } catch (const std::regex_error& e) {
            return std::string("Error: bad regex '") + pattern + "': " + e.what();
        }
    } else {
        matcher.needle      = pattern;
        matcher.needleLower = LowerAscii(pattern);
    }

    spdlog::info("[GrepTool] pattern='{}' path='{}' glob='{}' regex={} case={}",
                 pattern, subPath, fileGlob, regexMode, caseSensitive);

    // --- обход файлов ---
    struct FileHits {
        std::string path;
        std::vector<std::pair<int, std::string>> hits;  // lineNo, text
    };
    std::vector<FileHits> results;

    std::size_t totalMatches = 0;
    std::size_t totalBytes   = 0;
    std::size_t filesScanned = 0;
    bool        truncated    = false;

    auto processFile = [&](const fs::path& p) {
        if (filesScanned >= kMaxFiles || truncated) return;
        ++filesScanned;

        std::error_code fec;
        if (!fs::is_regular_file(p, fec)) return;

        const auto sz = fs::file_size(p, fec);
        if (fec || sz > kMaxFileSizeBytes) return;

        if (LooksBinary(p)) return;

        std::ifstream f(p, std::ios::binary);
        if (!f) return;

        FileHits fh;
        fh.path = fs::relative(p, root, fec).generic_string();
        if (fec || fh.path.empty()) fh.path = p.filename().string();

        std::string line;
        int lineNo = 0;
        while (std::getline(f, line)) {
            ++lineNo;
            if (!line.empty() && line.back() == '\r') line.pop_back();

            std::size_t pos = 0, len = 0;
            if (!matcher.Match(line, pos, len)) continue;

            fh.hits.emplace_back(lineNo, TrimLongLine(line));

            const std::size_t cost = fh.path.size() + line.size() + 16;
            totalBytes += cost;
            ++totalMatches;

            if (totalMatches >= maxMatches || totalBytes >= kMaxOutputBytes) {
                truncated = true;
                return;
            }
        }

        if (!fh.hits.empty()) results.push_back(std::move(fh));
    };

    // --- проверка глоба ---
    auto globMatch = [](const std::string& n, const std::string& g) {
        // Поддерживаем "*.ext" (по расширению) и точное имя.
        // Для "*.cpp; *.h" — пользователь делает два вызова.
        if (g.rfind("*.", 0) == 0) {
            const std::string ext = g.substr(1);  // ".cpp"
            return n.size() >= ext.size() &&
                   n.compare(n.size() - ext.size(), ext.size(), ext) == 0;
        }
        return n == g;
    };

    if (fs::is_regular_file(abs, ec)) {
        processFile(abs);
    } else {
        fs::recursive_directory_iterator it(
            abs, fs::directory_options::skip_permission_denied, ec);
        fs::recursive_directory_iterator end;

        while (it != end && !truncated && filesScanned < kMaxFiles) {
            const fs::path& p = it->path();

            if (it.depth() > kMaxDepth) {
                it.disable_recursion_pending();
                it.increment(ec);
                if (ec) ec.clear();
                continue;
            }

            std::error_code tec;
            if (it->is_directory(tec)) {
                const std::string name = p.filename().string();
                if (IsSkippedDir(name)) it.disable_recursion_pending();
                it.increment(ec);
                if (ec) ec.clear();
                continue;
            }

            if (it->is_regular_file(tec)) {
                if (fileGlob.empty() || globMatch(p.filename().string(), fileGlob))
                    processFile(p);
            }

            it.increment(ec);
            if (ec) ec.clear();
        }
    }

    // --- формируем вывод ---
    if (results.empty())
        return "No matches for '" + pattern + "' in " + subPath +
               (fileGlob.empty() ? "" : (" (glob=" + fileGlob + ")")) + ".";

    std::ostringstream out;
    out << "Search '" << pattern << "' in " << subPath;
    if (!fileGlob.empty()) out << " (glob=" << fileGlob << ")";
    if (regexMode)         out << " [regex]";
    if (!caseSensitive)    out << " [ignore-case]";
    out << "\n";
    out << "Found " << totalMatches << " match(es) in "
        << results.size() << " file(s):\n\n";

    for (const auto& fh : results) {
        out << fh.path << ":\n";
        for (const auto& [ln, txt] : fh.hits) {
            out << "  " << ln << ": " << txt << "\n";
        }
        out << "\n";
    }

    if (truncated) {
        out << "[... output truncated at " << totalMatches
            << " matches / " << kMaxOutputBytes << " bytes. "
            << "Уточни pattern, path или file_glob.]\n";
    }
    if (filesScanned >= kMaxFiles) {
        out << "[scanned only first " << kMaxFiles << " files. Сузь path.]\n";
    }

    return out.str();
}

} // namespace SHam::Systems