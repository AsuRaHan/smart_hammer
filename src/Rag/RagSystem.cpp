#include "Rag/RagSystem.h"

#include "Core/Log.h"
#include "Core/Platform.h"
#include "Core/WorkingDirectory.h"

// External libraries (RAG stack):
#include "hnswlib/hnswlib.h"              // vector index
#include "tree_sitter/api.h"              // tree-sitter core API
#include "tree-sitter-cpp.h"              // C++ grammar

// HTTP for remote embeddings (reuse the project's httplib).
#include <httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <unordered_set>

// Markdown grammar (compiled and linked elsewhere; declared here).
extern "C" const TSLanguage* tree_sitter_markdown(void);

namespace SHam {

namespace {

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::vector<std::string> tokenize(const std::string& text) {
    std::vector<std::string> tokens;
    std::string cur;
    for (char c : text) {
        if (std::isalnum((unsigned char)c)) {
            cur.push_back((char)std::tolower((unsigned char)c));
        } else if (!cur.empty()) {
            tokens.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) tokens.push_back(cur);
    return tokens;
}

const std::unordered_set<std::string>& stopwords() {
    static const std::unordered_set<std::string> sw = {
        "the", "and", "for", "to", "of", "a", "an", "is", "in", "on", "with",
        "as", "by", "at", "it", "this", "that", "are", "was", "were", "be",
        "or", "from", "into", "than", "their", "then", "there", "which",
        "who", "what", "when", "where", "will", "would", "should", "can",
        "has", "have", "had", "do", "does", "did", "not", "no", "so", "if"
    };
    return sw;
}

uint32_t hash_string(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

// L2-нормализация — InnerProductSpace + нормализованный вектор = косинус.
static std::vector<float> l2_normalize(std::vector<float> v) {
    float n = 0.0f;
    for (float x : v) n += x * x;
    n = std::sqrt(n);
    if (n > 0.0f) for (float& x : v) x /= n;
    return v;
}

std::string normalize_ext(const std::string& path) {
    auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    return to_lower(path.substr(dot));
}

bool ext_matches(const std::string& ext, const std::vector<std::string>& exts) {
    if (exts.empty()) return false;
    return std::find(exts.begin(), exts.end(), ext) != exts.end();
}

bool glob_to_regex(const std::string& glob, std::string& out) {
    out = "^";
    for (size_t i = 0; i < glob.size(); ++i) {
        char c = glob[i];
        if (c == '*') {
            // ** → любой путь, включая "/"
            if (i + 1 < glob.size() && glob[i + 1] == '*') {
                out += ".*";
                ++i;
            } else {
                out += "[^/]*";
            }
        } else if (c == '?') {
            out += "[^/]";
        } else if (c == '.') {
            out += "\\.";
        } else if (c == '/' || std::isalnum((unsigned char)c) ||
                   c == '_' || c == '-' || c == '+' || c == ' ') {
            out += c;
        } else {
            out += "\\";
            out += c;
        }
    }
    out += "$";
    return true;
}

bool path_matches_glob(const std::string& rel_path,
                       const std::vector<std::string>& globs) {
    for (const auto& g : globs) {
        std::string re;
        if (glob_to_regex(g, re)) {
            try {
                if (std::regex_match(rel_path, std::regex(re))) return true;
            } catch (const std::regex_error&) {
                // ignore malformed pattern
            }
        }
    }
    return false;
}

// Split a full URL into "scheme://host:port" and "/path".
void split_url(const std::string& url, std::string& base, std::string& path) {
    base = url;
    path = "/";
    auto scheme = url.find("://");
    size_t search_from = (scheme == std::string::npos) ? 0 : scheme + 3;
    auto slash = url.find('/', search_from);
    if (slash != std::string::npos) {
        base = url.substr(0, slash);
        path = url.substr(slash);
    }
}

} // namespace

// ---------------------------------------------------------------------------
// RagSystem
// ---------------------------------------------------------------------------

RagSystem::RagSystem(const RagConfig& cfg)
    : cfg_(cfg), m_working_dir() {
    load_index();
}

bool RagSystem::enabled() const {
    return cfg_.enabled;
}

const RagSystem::IndexConfig& RagSystem::index_config() const {
    return cfg_.index;
}

void RagSystem::set_index_config(const IndexConfig& cfg) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    cfg_.index = cfg;
}

RagSystem::EmbedderMode RagSystem::embedder_mode() const {
    return cfg_.embedder.mode;
}

std::vector<float> RagSystem::embed(const std::string& text) const {
    if (cfg_.embedder.mode != EmbedderMode::kRemote) {
        // Deterministic hashed fallback.
        std::vector<float> v(384, 0.0f);
        uint32_t h = hash_string(text);
        v[h % 384] = 1.0f;
        return v;
    }

    const auto& e = cfg_.embedder;
    std::string cache_key = std::to_string(hash_string(text));
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        auto it = embed_cache_.find(cache_key);
        if (it != embed_cache_.end()) return it->second;
    }

    std::vector<float> result = remote_embed(text, e);

    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (embed_cache_.size() > 1024) {
            embed_cache_.erase(embed_cache_.begin());
        }
        embed_cache_[cache_key] = result;
    }
    return result;
}

// ---------------------------------------------------------------------------
// Syntax-aware parsing (tree-sitter)
// ---------------------------------------------------------------------------

std::vector<std::string> RagSystem::parse_syntax(const std::string& filename,
                                                 const std::string& content) const {
    if (filename.empty()) {
        return parse_markdown(content);
    }

    const bool is_cpp = ext_matches(normalize_ext(filename),
                                    {".cpp", ".cc", ".cxx", ".hpp", ".hxx", ".h"});
    const bool is_c   = ext_matches(normalize_ext(filename), {".c", ".h"});

    const TSLanguage* lang = nullptr;
    if (is_cpp) lang = tree_sitter_cpp();
    else if (is_c) lang = tree_sitter_cpp(); // C/C++ grammar shared

    if (!lang) return parse_markdown(content);

    TSParser* parser = ts_parser_new();
    if (!parser) return parse_markdown(content);

    if (!ts_parser_set_language(parser, lang)) {
        ts_parser_delete(parser);
        return parse_markdown(content);
    }

    TSTree* tree = ts_parser_parse_string(parser, nullptr,
                                          content.c_str(),
                                          (uint32_t)content.size());
    ts_parser_delete(parser);
    if (!tree) return parse_markdown(content);

    std::vector<std::string> blocks;
    TSNode root = ts_tree_root_node(tree);
    uint32_t n = ts_node_child_count(root);
    for (uint32_t i = 0; i < n; ++i) {
        TSNode node = ts_node_child(root, i);
        if (ts_node_is_null(node) || !ts_node_is_named(node)) continue;

        uint32_t start = ts_node_start_byte(node);
        uint32_t end   = ts_node_end_byte(node);
        if (end <= start || end > content.size()) continue;

        std::string block = content.substr(start, end - start);
        bool all_ws = std::all_of(block.begin(), block.end(),
                                  [](unsigned char c) { return std::isspace(c); });
        if (!block.empty() && !all_ws) blocks.push_back(std::move(block));
    }

    ts_tree_delete(tree);
    if (blocks.empty()) return parse_markdown(content);
    return blocks;
}

// ---------------------------------------------------------------------------
// Markdown block parsing
// ---------------------------------------------------------------------------

std::vector<std::string> RagSystem::parse_markdown(const std::string& content) const {
    std::vector<std::string> blocks;

    const TSLanguage* lang = tree_sitter_markdown();
    if (lang) {
        TSParser* parser = ts_parser_new();
        if (parser && ts_parser_set_language(parser, lang)) {
            TSTree* tree = ts_parser_parse_string(parser, nullptr,
                                                  content.c_str(),
                                                  (uint32_t)content.size());
            if (tree) {
                TSNode root = ts_tree_root_node(tree);
                uint32_t n = ts_node_child_count(root);
                for (uint32_t i = 0; i < n; ++i) {
                    TSNode node = ts_node_child(root, i);
                    if (ts_node_is_null(node) || !ts_node_is_named(node)) continue;

                    uint32_t start = ts_node_start_byte(node);
                    uint32_t end   = ts_node_end_byte(node);
                    if (end <= start || end > content.size()) continue;

                    std::string block = content.substr(start, end - start);
                    size_t a = block.find_first_not_of(" \t\r\n");
                    size_t b = block.find_last_not_of(" \t\r\n");
                    if (a == std::string::npos) continue;
                    blocks.push_back(block.substr(a, b - a + 1));
                }
                ts_tree_delete(tree);
                if (!blocks.empty()) return blocks;
            }
        }
        if (parser) ts_parser_delete(parser);
    }

    // Fallback: split on blank lines.
    std::string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        size_t a = cur.find_first_not_of(" \t\r");
        size_t b = cur.find_last_not_of(" \t\r");
        if (a != std::string::npos) blocks.push_back(cur.substr(a, b - a + 1));
        cur.clear();
    };
    for (char c : content) {
        if (c == '\n') flush();
        else cur.push_back(c);
    }
    flush();
    return blocks;
}

// ---------------------------------------------------------------------------
// Chunking
// ---------------------------------------------------------------------------

std::vector<std::string> RagSystem::chunk(const std::string& content,
                                          const ChunkingConfig& cfg) const {
    std::vector<std::string> chunks;

    size_t chunk_size = cfg.chunk_size;
    if (chunk_size < cfg.min_chunk_size) chunk_size = cfg.min_chunk_size;
    if (chunk_size == 0) chunk_size = 1;

    // Split into lines.
    std::vector<std::string> lines;
    std::string cur;
    for (char c : content) {
        if (c == '\n') {
            lines.push_back(cur);
            cur.clear();
        } else if (c == '\r') {
            continue;
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    if (lines.empty()) return chunks;

    size_t pos = 0;
    while (pos < lines.size()) {
        size_t end = pos;
        size_t acc = 0;
        while (end < lines.size() && acc < chunk_size) {
            acc += lines[end].size() + 1;
            ++end;
        }
        if (acc > chunk_size && end > pos + 1) {
            --end;
        }
        if (end == pos) ++end; // safety: never loop forever

        std::string seg;
        for (size_t i = pos; i < end; ++i) {
            if (!seg.empty()) seg.push_back('\n');
            seg += lines[i];
        }
        if (!seg.empty()) chunks.push_back(std::move(seg));

        if (end >= lines.size()) break;

        size_t next = end;
        if (cfg.chunk_overlap < next) next = next - cfg.chunk_overlap;
        else next = 0;
        if (next <= pos) next = pos + 1; // safety: guarantee progress
        pos = next;
    }

    return chunks;
}

// ---------------------------------------------------------------------------
// Ingestion
// ---------------------------------------------------------------------------

RagSystem::DocumentId RagSystem::add_document(const std::string& filename,
                                              const std::string& content) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);

    if (chunks_.empty()) next_doc_id_ = 1; // fresh index

    DocumentId doc_id = next_doc_id_++;

    std::vector<std::string> blocks = parse_syntax(filename, content);
    if (blocks.empty()) {
        spdlog::warn("[Rag] parse produced no blocks for {}", filename);
        return 0;
    }

    // Join blocks with newlines so we keep boundary info for chunking.
    std::string joined;
    for (const auto& b : blocks) {
        joined += b;
        joined.push_back('\n');
    }

    std::vector<std::string> parts = chunk(joined, cfg_.index.chunking);
    if (parts.empty()) {
        spdlog::warn("[Rag] no chunks for {}", filename);
        return 0;
    }

    for (size_t ci = 0; ci < parts.size(); ++ci) {
        std::string& text = parts[ci];

        // Best-effort line numbers: find where this chunk starts in `joined`.
        int line_start = 1, line_end = 1;
        {
            std::string probe = text.substr(0, std::min<size_t>(text.size(), 64));
            size_t off = joined.find(probe);
            if (off != std::string::npos) {
                line_start = 1 + (int)std::count(joined.begin(), joined.begin() + off, '\n');
            }
            line_end = line_start + (int)std::count(text.begin(), text.end(), '\n');
        }

        std::vector<float> emb = l2_normalize(embed(text));

        IndexedChunk chunk_obj;
        chunk_obj.document_id = doc_id;
        chunk_obj.chunk_index = ci;
        chunk_obj.text = text;
        chunk_obj.filename = filename;
        chunk_obj.line_start = line_start;
        chunk_obj.line_end = line_end;
        chunk_obj.embedding = std::move(emb);

        chunks_.push_back(std::move(chunk_obj));

        // HNSW vector index (ANN). Label = global chunk index.
        try {
            if (!hnsw_index_ || hnsw_dim_ != emb.size()) {
                init_hnsw(emb.size());
            }
            if (hnsw_index_) {
                if (hnsw_index_->getCurrentElementCount() >= hnsw_index_->getMaxElements()) {
                    hnsw_max_elements_ = std::max<size_t>(hnsw_max_elements_ * 2,
                                                          hnsw_index_->getCurrentElementCount() + 256);
                    hnsw_index_->resizeIndex(hnsw_max_elements_);
                }
                (void)hnsw_index_->addPoint(emb.data(), (hnswlib::labeltype)chunks_.size());
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Rag] HNSW addPoint failed: {}", ex.what());
        }

        // Keyword index.
        std::vector<std::string> tokens = tokenize(text);
        for (auto& t : tokens) {
            if (t.size() < 2) continue;
            if (stopwords().count(t)) continue;
            keyword_docs_[t].push_back(doc_id);
        }
    }

    spdlog::info("[Rag] added doc id={} chunks={} for {}",
                 doc_id, parts.size(), filename);
    return doc_id;
}

RagSystem::CorpusStats RagSystem::index_directory(const std::string& root_path) {
    CorpusStats stats;
    std::error_code ec;

    std::filesystem::path root_abs = std::filesystem::absolute(root_path, ec);
    if (ec) {
        spdlog::warn("[Rag] cannot resolve {}: {}", root_path, ec.message());
        return stats;
    }

    std::filesystem::recursive_directory_iterator it(
        root_abs, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) {
        spdlog::warn("[Rag] cannot iterate {}: {}", root_abs.string(), ec.message());
        return stats;
    }

    const auto& sources = cfg_.index.sources;
    std::filesystem::recursive_directory_iterator end;

    for (; it != end; it.increment(ec)) {
        if (ec) { ec.clear(); continue; }

        const auto& entry = *it;

        // Относительный путь от корня, всегда с прямыми слэшами.
        std::filesystem::path rel_path;
        try {
            rel_path = std::filesystem::relative(entry.path(), root_abs, ec);
            if (ec) { ec.clear(); rel_path = entry.path().filename(); }
        } catch (...) {
            rel_path = entry.path().filename();
        }
        std::string rel = rel_path.generic_string();  // "src/Core/Config.cpp"
        if (rel.empty()) continue;

        // --- директории: если матчится exclude — пропускаем всё поддерево ---
        if (entry.is_directory(ec) && !ec) {
            // Проверяем и "build", и "build/" — чтобы работали оба варианта паттерна.
            bool skip = path_matches_glob(rel, sources.exclude_globs)
                     || path_matches_glob(rel + "/", sources.exclude_globs)
                     || path_matches_glob(rel + "/**", sources.exclude_globs);
            if (skip) {
                it.disable_recursion_pending();
                spdlog::debug("[Rag] skipping dir {}", rel);
            }
            continue;
        }
        if (ec) { ec.clear(); continue; }

        if (!entry.is_regular_file(ec) || ec) { ec.clear(); continue; }

        // --- файлы ---
        std::string ext = normalize_ext(rel);
        if (!ext_matches(ext, sources.include_ext)) continue;
        if (path_matches_glob(rel, sources.exclude_globs)) {
            spdlog::debug("[Rag] skipping file {}", rel);
            continue;
        }
        if (!sources.include_globs.empty() &&
            !path_matches_glob(rel, sources.include_globs)) {
            continue;
        }

        std::ifstream in(entry.path(), std::ios::binary);
        if (!in) continue;
        std::string content;
        char buf[8192];
        while (in && content.size() < sources.max_file_bytes) {
            in.read(buf, sizeof(buf));
            std::streamsize r = in.gcount();
            if (r > 0) content.append(buf, (size_t)r);
        }
        if (content.empty()) continue;

        DocumentId id = add_document(rel, content);
        if (id != 0) {
            ++stats.file_count;
            stats.byte_count += content.size();
        }
    }

    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        stats.chunk_count = chunks_.size();
    }
    spdlog::info("[Rag] indexed {} files, {} chunks, {} bytes",
                 stats.file_count, stats.chunk_count, stats.byte_count);
    return stats;
}

// Индексирует корень рабочей директории с дефолтными exclude-globs
// (build/**, .git/**, external/**, data/**).
RagSystem::CorpusStats RagSystem::index_project() {
    // Дефолтные exclude-globs для индексации всего проекта целиком.
    // Меняем только sources.exclude_globs — не трогаем embedder и другие
    // настройки индекса, заданные в RagConfig.
    std::vector<std::string> excludes = {
        "build/**", ".git/**", "external/**", "data/**",
    };
    // Не держим mutex_ здесь: index_directory() уже захватывает его сам
    // (строка ~553) для подсчёта chunk_count. Держать lock и вызывать
    // index_directory() → рекурсивный захват → deadlock.
    cfg_.index.sources.exclude_globs = excludes;
    return index_directory(m_working_dir.ToUtf8());
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

std::vector<RagSystem::SearchResult>
RagSystem::search(const std::string& query, int top_k, bool with_meta) const {
    std::vector<SearchResult> results;
    if (top_k <= 0) top_k = cfg_.index.top_k;
    if (top_k <= 0) top_k = 10;

    std::lock_guard<std::recursive_mutex> lock(mutex_);

    std::vector<float> q_emb = embed(query);
    float qn = 0.0f;
    for (float v : q_emb) qn += v * v;
    qn = std::sqrt(qn);
    if (qn > 0.0f) {
        for (float& v : q_emb) v /= qn;
    }

    // Pre-tokenize the query once.
    std::unordered_map<std::string, int> q_counts;
    if (cfg_.index.hybrid.enabled) {
        for (auto& t : tokenize(query)) {
            if (t.size() >= 2) q_counts[t]++;
        }
    }

    struct Scored {
        size_t global_idx;
        float score;
    };
    std::vector<Scored> scored;

    // ANN-индекс (HNSW) при наличии; иначе линейный перебор (fallback).
    if (hnsw_index_ && !q_emb.empty() && hnsw_dim_ == q_emb.size()) {
        hnsw_index_->setEf(cfg_.index.hnsw.ef_search);
        size_t k = std::min<size_t>(chunks_.size(),
                                    std::max<size_t>((size_t)top_k * 4, 64));
        auto result = hnsw_index_->searchKnn(q_emb.data(), k);
        try {
            while (!result.empty()) {
                auto top = result.top();
                result.pop();
                float sim = 1.0f - top.first; // hnswlib InnerProductSpace: distance = 1 - cos
                if (sim < 0.0f) sim = 0.0f;
                scored.push_back({(size_t)top.second, sim});
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Rag] HNSW searchKnn failed: {}", ex.what());
        }
    } else {
        for (size_t gi = 0; gi < chunks_.size(); ++gi) {
            const auto& ch = chunks_[gi];

            std::vector<float> c = ch.embedding;
            float cn = 0.0f;
            for (float v : c) cn += v * v;
            cn = std::sqrt(cn);

            float dot = 0.0f;
            if (cn > 0.0f) {
                for (float& v : c) v /= cn;
                size_t n = std::min(q_emb.size(), c.size());
                for (size_t i = 0; i < n; ++i) dot += q_emb[i] * c[i];
            }
            if (dot < 0.0f) dot = 0.0f;

            scored.push_back({gi, dot});
        }
    }

    // Гибридное переранжирование по кандидатам (только для них).
    if (cfg_.index.hybrid.enabled) {
        for (auto& s : scored) {
            float kw = 0.0f;
            for (const auto& kv : q_counts) {
                auto it = keyword_docs_.find(kv.first);
                if (it == keyword_docs_.end()) continue;
                const auto& ids = it->second;
                if (std::find(ids.begin(), ids.end(), s.global_idx) != ids.end()) {
                    kw += (float)kv.second * (float)cfg_.index.hybrid.keyword_weight;
                }
            }
            s.score += kw;
        }
    }

    std::sort(scored.begin(), scored.end(),
              [](const Scored& a, const Scored& b) { return a.score > b.score; });

    size_t take = std::min<size_t>((size_t)top_k, scored.size());
    results.reserve(take);
    for (size_t i = 0; i < take; ++i) {
        const auto& s = scored[i];
        const auto& ch = chunks_[s.global_idx];
        SearchResult r;
        r.id = ch.document_id;
        r.chunk_text = ch.text;
        r.score = s.score;
        if (with_meta) {
            r.filename = ch.filename;
            r.line_start = ch.line_start;
            r.line_end = ch.line_end;
        }
        results.push_back(std::move(r));
    }
    return results;
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------

void RagSystem::init_hnsw(size_t dim) {
    if (dim == 0) return;

    // Если размерность изменилась — старый индекс несовместим.
    if (hnsw_index_ && hnsw_dim_ != dim) {
        reset_hnsw();
    }
    if (hnsw_index_) return; // уже готов

    hnsw_dim_ = dim;
    hnsw_max_elements_ = std::max<size_t>(1024, chunks_.size() + 256);

    // Для cosine hnswlib сам нормализует векторы — InnerProductSpace + L2-норм = косинус.
    hnsw_space_ = std::make_unique<hnswlib::InnerProductSpace>(dim);
    hnsw_index_ = std::make_unique<hnswlib::HierarchicalNSW<float>>(
        hnsw_space_.get(),
        hnsw_max_elements_,
        cfg_.index.hnsw.M,
        cfg_.index.hnsw.ef_construction);
    hnsw_index_->setEf(cfg_.index.hnsw.ef_search);
}

void RagSystem::reset_hnsw() {
    hnsw_index_.reset();
    hnsw_space_.reset();
    hnsw_dim_ = 0;
}

void RagSystem::save_index() {
    if (!cfg_.enabled) return;
    const auto& idx = cfg_.index;

    std::error_code ec;
    std::filesystem::create_directories(idx.dir, ec);
    if (ec) {
        spdlog::warn("[Rag] cannot create index dir {}: {}", idx.dir, ec.message());
        return;
    }

    std::filesystem::path dir = idx.dir;

    {
        std::ofstream out(dir / "chunks.json", std::ios::binary);
        if (!out) {
            spdlog::warn("[Rag] cannot write chunks.json");
            return;
        }
        for (const auto& ch : chunks_) {
            out << ch.document_id << '\x1f'
                << ch.chunk_index   << '\x1f'
                << ch.line_start    << '\x1f'
                << ch.line_end      << '\x1f'
                << ch.filename      << '\x1f'
                << ch.text.size()   << '\x1f'
                << ch.text;
            out << '\x1e' << ch.embedding.size();
            for (float v : ch.embedding) out << ' ' << v;
            out << '\n';
        }
    }

    {
        std::ofstream kw(dir / "keywords.json", std::ios::binary);
        for (const auto& kv : keyword_docs_) {
            kw << kv.first << '\x1f' << kv.second.size();
            for (auto id : kv.second) kw << ' ' << id;
            kw << '\n';
        }
    }

    // HNSW binary index (if built).
    if (hnsw_index_) {
        try {
            std::filesystem::path hnsw_path = dir / "hnsw.bin";
            hnsw_index_->saveIndex(hnsw_path.string());
        } catch (const std::exception& ex) {
            spdlog::warn("[Rag] HNSW saveIndex failed: {}", ex.what());
        }
    }

    spdlog::info("[Rag] saved index to {} ({} chunks)", idx.dir, chunks_.size());
}

void RagSystem::load_index() {
    if (!cfg_.enabled) {
        chunks_.clear();
        keyword_docs_.clear();
        return;
    }

    const std::filesystem::path dir = cfg_.index.dir;
    std::ifstream in(dir / "chunks.json", std::ios::binary);
    if (!in) {
        spdlog::debug("[Rag] no persisted index at {}", cfg_.index.dir);
        return;
    }

    chunks_.clear();
    keyword_docs_.clear();
    next_doc_id_ = 1;

    std::string line;
    while (std::getline(in, line)) {
        // fields: doc_id \x1f chunk_idx \x1f line_start \x1f line_end \x1f filename \x1f text_size \x1f text \x1e n_emb ...
        std::vector<size_t> seps;
        for (size_t i = 0; i < line.size(); ++i) if (line[i] == '\x1f') seps.push_back(i);
        if (seps.size() < 6) continue;

        auto field = [&](size_t k) {
            size_t a = seps[k] + 1;
            size_t b = (k + 1 < seps.size()) ? seps[k + 1] : line.size();
            return line.substr(a, b - a);
        };

        size_t rs = line.find('\x1e', seps.back());
        if (rs == std::string::npos) continue;

        IndexedChunk ch;
        try {
            ch.document_id = (DocumentId)std::stoul(line.substr(0, seps[0]));
            ch.chunk_index = (size_t)std::stoul(field(0));
            ch.line_start  = std::stoi(field(1));
            ch.line_end    = std::stoi(field(2));
            ch.filename    = field(3);
            // field(4) = text size, we can ignore it because we have the raw
            // byte slice between seps[5] and rs.
            size_t text_begin = seps[5] + 1;
            ch.text = line.substr(text_begin, rs - text_begin);
        } catch (const std::exception&) {
            continue;
        }

        std::stringstream ss(line.substr(rs + 1));
        size_t nemb = 0;
        ss >> nemb;
        ch.embedding.resize(nemb);
        for (size_t i = 0; i < nemb; ++i) ss >> ch.embedding[i];

        if (ch.document_id >= next_doc_id_) next_doc_id_ = ch.document_id + 1;
        chunks_.push_back(std::move(ch));
    }

    // Rebuild keyword index.
    for (const auto& ch : chunks_) {
        for (auto& t : tokenize(ch.text)) {
            if (t.size() < 2) continue;
            if (stopwords().count(t)) continue;
            keyword_docs_[t].push_back(ch.document_id);
        }
    }

    // Rebuild HNSW vector index from persisted embeddings.
    // dim is taken from the first chunk's embedding (embedder dimension).
    size_t dim = chunks_.empty() ? 0 : chunks_[0].embedding.size();
    if (dim > 0) {
        init_hnsw(dim);
        if (hnsw_index_) {
            std::error_code ec;
            std::filesystem::path hnsw_path = dir / "hnsw.bin";
            if (std::filesystem::exists(hnsw_path, ec)) {
                try {
                    hnsw_index_->loadIndex(hnsw_path.string(), hnsw_space_.get(), hnsw_index_->getMaxElements());
                    hnsw_index_->setEf(cfg_.index.hnsw.ef_search);
                } catch (const std::exception& ex) {
                    spdlog::warn("[Rag] HNSW loadIndex failed: {}", ex.what());
                }
            }
        }
    }

    spdlog::info("[Rag] loaded {} chunks from {}", chunks_.size(), cfg_.index.dir);
}

void RagSystem::build_keyword_index() {
    keyword_docs_.clear();
    for (const auto& ch : chunks_) {
        for (auto& t : tokenize(ch.text)) {
            if (t.size() < 2) continue;
            if (stopwords().count(t)) continue;
            keyword_docs_[t].push_back(ch.document_id);
        }
    }
    spdlog::debug("[Rag] keyword index built: {} terms", keyword_docs_.size());
}

RagSystem::CorpusStats RagSystem::stats() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    CorpusStats s;
    s.chunk_count = chunks_.size();
    for (const auto& ch : chunks_) s.byte_count += ch.text.size();
    return s;
}

void RagSystem::clear() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    chunks_.clear();
    keyword_docs_.clear();
    embed_cache_.clear();
    reset_hnsw();
    next_doc_id_ = 1;
    spdlog::info("[Rag] index cleared");
}

// ---------------------------------------------------------------------------
// Remote embeddings (Ollama / OpenAI-compatible)
// ---------------------------------------------------------------------------

std::vector<float> remote_embed(const std::string& text,
                                const RagSystem::EmbedderConfig& e) {
    std::string input = text;
    const size_t max_input = 512;
    if (input.size() > max_input) input = input.substr(0, max_input);

    // Escape JSON string.
    auto json_escape = [](const std::string& s) {
        std::string out;
        out.reserve(s.size() + 8);
        for (char c : s) {
            switch (c) {
                case '"':  out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n";  break;
                case '\r': out += "\\r";  break;
                case '\t': out += "\\t";  break;
                default:   out += c;
            }
        }
        return out;
    };

    nlohmann::json req;
    req["model"] = e.model;
    req["input"] = json_escape(input);
    std::string body = req.dump();

    std::string base, path;
    split_url(e.base_url, base, path);

    httplib::Client cli(base);
    cli.set_read_timeout(e.timeout_sec, 0);
    cli.set_write_timeout(e.timeout_sec, 0);
    cli.set_connection_timeout(e.timeout_sec, 0);

    httplib::Headers headers;
    headers.emplace("Content-Type", "application/json");
    if (!e.api_key.empty()) {
        headers.emplace("Authorization", "Bearer " + e.api_key);
    }

    auto res = cli.Post(path.c_str(), headers, body, "application/json");
    if (!res) {
        spdlog::warn("[Rag] embed POST to {} failed: {}",
                     e.base_url, httplib::to_string(res.error()));
        return {};
    }
    if (res->status != 200) {
        spdlog::warn("[Rag] embed POST to {} returned status {}",
                     e.base_url, res->status);
        return {};
    }

    nlohmann::json j;
    try {
        j = nlohmann::json::parse(res->body);
    } catch (const std::exception& ex) {
        spdlog::warn("[Rag] failed to parse embed response: {}", ex.what());
        return {};
    }

    std::vector<float> out;

    // Ollama: { "embeddings": [[...]] } or { "embedding": [...] }
    if (j.contains("embeddings") && j["embeddings"].is_array() &&
        !j["embeddings"].empty() && j["embeddings"][0].is_array()) {
        for (const auto& v : j["embeddings"][0]) {
            out.push_back(v.get<float>());
        }
        return out;
    }
    if (j.contains("embedding") && j["embedding"].is_array()) {
        for (const auto& v : j["embedding"]) out.push_back(v.get<float>());
        return out;
    }

    // OpenAI: { "data": [ { "embedding": [...] } ] }
    if (j.contains("data") && j["data"].is_array() && !j["data"].empty()) {
        const auto& first = j["data"][0];
        if (first.contains("embedding") && first["embedding"].is_array()) {
            for (const auto& v : first["embedding"]) out.push_back(v.get<float>());
        }
    }

    return out;
}

} // namespace SHam