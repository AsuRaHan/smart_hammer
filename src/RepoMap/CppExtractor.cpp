#include "CppExtractor.h"
#include "tree-sitter-cpp.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string_view>

namespace SHam::Systems::RepoMap {
namespace {

const char* const kTargetTypes[] = {
    "template_declaration",
    "concept_definition",
    "class_specifier",
    "struct_specifier",
    "enum_specifier",
    "function_definition",
    "field_declaration",
    "declaration",
};

bool IsTargetType(std::string_view type) {
    for (const char* t : kTargetTypes) {
        if (type == t) return true;
    }
    return false;
}

// Узлы-контейнеры, внутрь которых нужно спускаться рекурсивно
bool ShouldRecurseInto(std::string_view type) {
    return type == "translation_unit"
        || type == "namespace_definition"
        || type == "declaration_list"
        || type == "field_declaration_list"
        || type == "linkage_specification"
        || type == "class_specifier"
        || type == "struct_specifier";
}

std::string Trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string CountLeadingSpaces(const std::string& line) {
    size_t n = 0;
    for (const char c : line) {
        if (c == ' ' || c == '\t') ++n;
        else break;
    }
    return std::string(n, ' ');
}

std::string FirstLineSnippet(const std::string& text, std::string_view nodeType) {
    const size_t nl = text.find('\n');
    std::string snippet = Trim(text.substr(0, nl == std::string::npos ? text.size() : nl));

    // Если это template<...>, за которым на следующей строке идёт объявление — склеиваем две строки
    if (nodeType == "template_declaration" && nl != std::string::npos) {
        const size_t nextStart = nl + 1;
        const size_t nextNl = text.find('\n', nextStart);
        std::string second = Trim(text.substr(nextStart, nextNl == std::string::npos ? text.size() - nextStart : nextNl - nextStart));
        if (!second.empty()) {
            snippet += " " + second;
        }
    }

    // Убираем открывающую фигурную скобку тела в конце сигнатуры для компактности
    if (!snippet.empty() && snippet.back() == '{') {
        snippet.pop_back();
        snippet = Trim(snippet);
    }

    if (snippet.size() > 200) {
        snippet.resize(200);
        snippet += "...";
    }
    return snippet;
}

std::string NormalizePathForMatching(const std::string& path) {
    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        if (c == '/' || c == '\\') out += '\\';
        else out += c;
    }
    while (!out.empty() && out.back() == '\\') out.pop_back();
    return out;
}

bool PathContainsDir(const std::string& filePath, const std::string& dir) {
    const std::string base = NormalizePathForMatching(dir);
    const std::string file = NormalizePathForMatching(filePath);
    if (base.empty()) return true;
    if (file.size() < base.size()) return false;
    if (file.compare(0, base.size(), base) != 0) return false;
    return file.size() == base.size() || file[base.size()] == '\\';
}

void CollectEntries(TSNode node, const std::string& text, std::vector<Entry>& out) {
    if (ts_node_is_null(node)) return;

    const char* rawType = ts_node_type(node);
    const std::string_view type = rawType ? rawType : "";

    if (ts_node_is_named(node) && IsTargetType(type)) {
        // Пропускаем предварительные объявления без тела и без полей, если нужно,
        // или оставляем всё целевое, кроме пустых ';'
        uint32_t sb = ts_node_start_byte(node);
        uint32_t eb = ts_node_end_byte(node);
        if (eb > sb && eb <= text.size()) {
            const std::string src = text.substr(sb, eb - sb);
            const std::string snippet = FirstLineSnippet(src, type);
            if (!snippet.empty() && snippet != ";") {
                TSPoint sp = ts_node_start_point(node);
                Entry e;
                e.snippet = snippet;
                e.name = snippet;
                e.line = static_cast<int>(sp.row) + 1;
                e.column = static_cast<int>(sp.column);
                e.start_byte = static_cast<int>(sb);
                e.end_byte = static_cast<int>(eb);
                e.indent = CountLeadingSpaces(src);
                e.kind = std::string(type);
                out.push_back(std::move(e));
            }
        }
    }

    // Не дублируем содержимое template_declaration на следующем шаге, если он уже обработан,
    // но заходим внутрь классов/структур и пространств имён.
    if (type == "template_declaration") {
        uint32_t count = ts_node_child_count(node);
        for (uint32_t i = 0; i < count; ++i) {
            TSNode child = ts_node_child(node, i);
            const char* cType = ts_node_type(child);
            if (cType && (std::string_view(cType) == "class_specifier" || std::string_view(cType) == "struct_specifier")) {
                CollectEntries(child, text, out);
            }
        }
        return;
    }

    if (ShouldRecurseInto(type)) {
        uint32_t count = ts_node_child_count(node);
        for (uint32_t i = 0; i < count; ++i) {
            CollectEntries(ts_node_child(node, i), text, out);
        }
    }
}

} // namespace

CppExtractor::CppExtractor(const std::string& filePath)
    : m_filePath(filePath), m_language(tree_sitter_cpp()), m_parser(ts_parser_new()) {
    if (!m_language || !m_parser || !ts_parser_set_language(m_parser, m_language)) {
        m_valid.store(false);
    }
}

CppExtractor::~CppExtractor() {
    if (m_parser) {
        ts_parser_delete(m_parser);
    }
}

bool CppExtractor::parse() {
    m_entries.clear();
    std::string text;
    try {
        std::ifstream in(std::filesystem::path(m_filePath), std::ios::binary);
        if (!in) {
            Entry e;
            e.kind = "parse-error";
            e.name = m_filePath;
            m_entries.push_back(std::move(e));
            return false;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        text = ss.str();

        if (!m_parser || !m_language) {
            m_valid.store(false);
            return false;
        }

        TSTree* tree = ts_parser_parse_string(m_parser, nullptr, text.data(), static_cast<uint32_t>(text.size()));
        if (!tree) {
            m_valid.store(false);
            return false;
        }

        TSNode root = ts_tree_root_node(tree);
        CollectEntries(root, text, m_entries);

        ts_tree_delete(tree);
        m_valid.store(true);
        return true;
    } catch (const std::exception&) {
        Entry e;
        e.name = m_filePath;
        e.kind = "regex-fallback";
        try {
            std::regex patterns(
                R"((concept|enum\s+(?:class|struct)|class|struct|namespace)\s+[A-Za-z_][A-Za-z0-9_]*)");
            for (std::sregex_iterator it(text.begin(), text.end(), patterns), end; it != end; ++it) {
                Entry reEntry;
                reEntry.name = (*it).str();
                reEntry.snippet = FirstLineSnippet((*it).str(), "regex-fallback");
                reEntry.kind = "regex-fallback";
                m_entries.push_back(std::move(reEntry));
            }
        } catch (...) {
            e.kind = "parse-error";
            m_entries.push_back(std::move(e));
        }
        return false;
    }
}

std::string CppExtractor::render(const std::string& path, int maxTokens) const {
    if (m_entries.empty()) return "";
    if (path != "." && !PathContainsDir(m_filePath, path)) return "";

    std::vector<Entry> sorted = m_entries;
    std::stable_sort(sorted.begin(), sorted.end(),
        [](const Entry& a, const Entry& b) { return a.line < b.line; });

    std::ostringstream out;
    out << m_filePath << ":\n";
    for (const Entry& e : sorted) {
        out << "  " << e.line << ": " << e.snippet << "\n";
        if (maxTokens > 0 && static_cast<int>(out.str().size() / 4) >= maxTokens) break;
    }
    return out.str();
}

void CppExtractor::invalidate() {
    m_valid.store(false);
    m_entries.clear();
}

} // namespace SHam::Systems::RepoMap
