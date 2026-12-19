#include "CppExtractor.h"
#include "tree-sitter-cpp.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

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
};

bool IsTargetType(const char* type) {
    if (!type) return false;
    for (const char* t : kTargetTypes) {
        if (std::string(type) == t) return true;
    }
    return false;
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

std::string FirstLineSnippet(const std::string& text) {
    const size_t nl = text.find('\n');
    const std::string first = text.substr(0, nl == std::string::npos ? text.size() : nl);
    std::string trimmed = Trim(first);
    if (trimmed.size() > 200) {
        trimmed.resize(200);
        trimmed += "...";
    }
    return trimmed;
}

} // namespace

CppExtractor::CppExtractor(const std::string& filePath)
    : m_filePath(filePath), m_language(tree_sitter_cpp()), m_parser(ts_parser_new()) {
    if (!m_language || !m_parser) {
        m_valid.store(false);
    }
}

CppExtractor::~CppExtractor() {
    if (m_parser) {
        ts_parser_delete(m_parser);
    }
}

bool CppExtractor::parse() {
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

        const TSLanguage* lang = tree_sitter_cpp();
        TSParser* parser = ts_parser_new();
        ts_parser_set_language(parser, lang);

        TSTree* tree = ts_parser_parse_string(parser, nullptr, text.data(), static_cast<uint32_t>(text.size()));
        if (!tree) {
            ts_parser_delete(parser);
            return false;
        }

        TSNode root = ts_tree_root_node(tree);
        uint32_t count = ts_node_child_count(root);
        for (uint32_t i = 0; i < count; ++i) {
            TSNode node = ts_node_child(root, i);
            if (ts_node_is_null(node) || !ts_node_is_named(node)) continue;
            const char* type = ts_node_type(node);
            if (!IsTargetType(type)) continue;

            uint32_t sb = ts_node_start_byte(node);
            uint32_t eb = ts_node_end_byte(node);
            if (eb <= sb || eb > text.size()) continue;

            const std::string src = text.substr(sb, eb - sb);
            TSPoint sp = ts_node_start_point(node);
            Entry e;
            e.snippet = FirstLineSnippet(src);
            e.name = e.snippet;
            e.line = static_cast<int>(sp.row) + 1;
            e.column = static_cast<int>(sp.column);
            e.start_byte = static_cast<int>(sb);
            e.end_byte = static_cast<int>(eb);
            e.indent = CountLeadingSpaces(src);
            e.kind = type;
            m_entries.push_back(std::move(e));
        }

        ts_tree_delete(tree);
        ts_parser_delete(parser);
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
                reEntry.snippet = FirstLineSnippet((*it).str());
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
    if (path != "." && m_filePath.find(path) == std::string::npos) return "";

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