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
#include <cstring>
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

// Магическое число записи chunks.bin ('RAGC').
static constexpr uint32_t kChunkRecordMagic = 0x52414743u;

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
// Incremental indexing: file meta-map + removal + HNSW rebuild
// ---------------------------------------------------------------------------

namespace {
    static constexpr uint32_t kFileRecordMagic = 0x52414746u; // 'RAGF'

    static std::uint64_t file_mtime_count(const std::filesystem::path& p) {
        std::error_code ec;
        auto t = std::filesystem::last_write_time(p, ec);
        if (ec) return 0;
        return (std::uint64_t)t.time_since_epoch().count();
    }
}

// remove_document_locked: удаляет чанки doc_id из chunks_/keyword_docs_.
// HNSW не трогаем точечно — помечаем пересборку целиком (hnswlib штатно удалить не умеет,
// а chunks_ нужно переиндексировать, чтобы индексы совпадали).
void RagSystem::remove_document_locked(std::uint32_t doc_id) {
    // 1) Удаляем чанки и собираем оставшиеся, чтобы не трогать их позиции.
    spdlog::debug("[Rag] remove_document_locked: removing doc_id={} (have {} chunks)", doc_id, chunks_.size());
    std::vector<IndexedChunk> kept;
    kept.reserve(chunks_.size());
    for (auto& ch : chunks_) {
        if (ch.document_id != doc_id) kept.push_back(std::move(ch));
    }
    chunks_.swap(kept);

    // 2) Удаляем doc_id из keyword-индекса.
    for (auto it = keyword_docs_.begin(); it != keyword_docs_.end(); ) {
        auto& v = it->second;
        v.erase(std::remove(v.begin(), v.end(), doc_id), v.end());
        if (v.empty()) it = keyword_docs_.erase(it);
        else ++it;
    }
}

// file_changed: сверяет mtime+size файла с мета-картой. true = файл изменился.
bool RagSystem::file_changed(const std::filesystem::path& full,
                             const std::string& rel,
                             std::uint64_t& out_mtime,
                             std::uint64_t& out_size) const {
    out_mtime = file_mtime_count(full);
    std::error_code ec;
    out_size = (std::uint64_t)std::filesystem::file_size(full, ec);
    if (ec) out_size = 0;

    auto it = file_records_.find(rel);
    if (it == file_records_.end()) return true;              // новый файл
    if (it->second.mtime != out_mtime) return true;          // изменён
    if (it->second.size != out_size) return true;            // изменён
    return false;
}

// rebuild_hnsw_locked: полная пересборка HNSW из актуального chunks_.
// Дорого, но срабатывает только когда что-то реально поменялось.
void RagSystem::rebuild_hnsw_locked() {
    spdlog::info("[Rag] rebuild_hnsw: {} chunks dim={} (was {} elements)",
                 chunks_.size(), chunks_.empty() ? 0 : chunks_[0].embedding.size(),
                 hnsw_index_ ? hnsw_index_->getCurrentElementCount() : 0);
    reset_hnsw();
    if (chunks_.empty()) return;

    const size_t dim = chunks_[0].embedding.size();
    if (dim == 0) return;

    init_hnsw(dim);
    if (!hnsw_index_) return;

    for (size_t i = 0; i < chunks_.size(); ++i) {
        const auto& e = chunks_[i].embedding;
        if (e.size() != dim) continue;
        if (hnsw_index_->getCurrentElementCount() >= hnsw_index_->getMaxElements()) {
            hnsw_max_elements_ = std::max<size_t>(
                hnsw_max_elements_ * 2,
                hnsw_index_->getCurrentElementCount() + 256);
            hnsw_index_->resizeIndex(hnsw_max_elements_);
        }
        try {
            (void)hnsw_index_->addPoint(e.data(), (hnswlib::labeltype)i);
        } catch (const std::exception& ex) {
            spdlog::warn("[Rag] HNSW rebuild addPoint failed: {}", ex.what());
        }
    }
}

// append_file_record_locked: дописывает FileRecord в files.bin (append-only).
void RagSystem::append_file_record_locked(const FileRecord& rec) {
    std::error_code ec;
    std::filesystem::create_directories(cfg_.index.dir, ec);
    if (ec) return;

    std::filesystem::path path =
        std::filesystem::path(cfg_.index.dir) / "files.bin";

    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (!out) return;

    const uint32_t path_len = (uint32_t)rec.path.size();
    const uint32_t rec_size = 4 + path_len + 8 + 8 + 4; // magic + rec_size + path_len + mtime + size + document_id

    out.write(reinterpret_cast<const char*>(&kFileRecordMagic), 4);
    out.write(reinterpret_cast<const char*>(&rec_size), 4);
    out.write(reinterpret_cast<const char*>(&path_len), 4);
    out.write(rec.path.data(), path_len);
    out.write(reinterpret_cast<const char*>(&rec.mtime), 8);
    out.write(reinterpret_cast<const char*>(&rec.size), 8);
    out.write(reinterpret_cast<const char*>(&rec.document_id), 4);
    out.flush();
}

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
    spdlog::info("[Rag] add_document: parsing {} ({} bytes)", filename, content.size());

    if (chunks_.empty()) next_doc_id_ = 1; // fresh index

    DocumentId doc_id = next_doc_id_++;

    std::vector<std::string> blocks = parse_syntax(filename, content);
    spdlog::debug("[Rag] add_document: parse_syntax({}) -> {} blocks", filename, blocks.size());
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
        spdlog::debug("[Rag] add_document: chunk {}/{} emb_dim={} text_len={}", ci + 1, parts.size(), emb.size(), text.size());

        IndexedChunk chunk_obj;
        chunk_obj.document_id = doc_id;
        chunk_obj.chunk_index = ci;
        chunk_obj.text = text;
        chunk_obj.filename = filename;
        chunk_obj.line_start = line_start;
        chunk_obj.line_end = line_end;
        chunk_obj.embedding = std::move(emb);

        // Label = 0-based index in chunks_ (matches load_index / rebuild_hnsw_locked).
        // Запоминаем ДО push_back, чтобы он совпал с индексом только что добавленного чанка.
        const size_t label = chunks_.size();
        chunks_.push_back(std::move(chunk_obj));

        // HNSW vector index (ANN). Label = global chunk index.
        try {
            const auto& stored_emb = chunks_[label].embedding;

            if (!hnsw_index_ || hnsw_dim_ != stored_emb.size()) {
                init_hnsw(stored_emb.size());
            }
            if (hnsw_index_ && !stored_emb.empty()) {
                if (hnsw_index_->getCurrentElementCount() >= hnsw_index_->getMaxElements()) {
                    hnsw_max_elements_ = std::max<size_t>(hnsw_max_elements_ * 2,
                                                          hnsw_index_->getCurrentElementCount() + 256);
                    hnsw_index_->resizeIndex(hnsw_max_elements_);
                }
                (void)hnsw_index_->addPoint(stored_emb.data(), (hnswlib::labeltype)label);
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Rag] HNSW addPoint failed for {}: {}", filename, ex.what());
        }

        // Keyword index.
        std::vector<std::string> tokens = tokenize(text);
        for (auto& t : tokens) {
            if (t.size() < 2) continue;
            if (stopwords().count(t)) continue;
            keyword_docs_[t].push_back(doc_id);
        }
    }

    spdlog::info("[Rag] added doc id={} chunks={} for {} (total chunks={})",
                 doc_id, parts.size(), filename, chunks_.size());
    spdlog::info("[Rag] save_index (add_document): doc={} chunks={} -> {}",
                 doc_id, parts.size(), filename);
    save_index();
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

    // Файлы, переиндексированные или удалённые в этом обходе — HNSW пересоберём один раз.
    bool need_hnsw_rebuild = false;
    std::vector<std::string> seen_paths;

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

        seen_paths.push_back(rel);

        // --- инкрементальная проверка (пропускаем файлы с неизменным mtime+size) ---
        if (cfg_.index.incremental) {
            std::uint64_t mt = 0, sz = 0;
            if (!file_changed(entry.path(), rel, mt, sz)) {
                spdlog::debug("[Rag] unchanged: {}", rel);
                continue;
            }
            // Если файл уже индексировался — удаляем его старые чанки.
            auto rec_it = file_records_.find(rel);
            if (rec_it != file_records_.end()) {
                remove_document_locked(rec_it->second.document_id);
                need_hnsw_rebuild = true;
            }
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
            spdlog::debug("[Rag] indexed {} -> doc_id={} (file_count={} chunks={})", rel, id, stats.file_count, chunks_.size());
            ++stats.file_count;
            stats.byte_count += content.size();

            // Запоминаем mtime/size для этого файла (новая версия записи).
            FileRecord rec;
            rec.path = rel;
            rec.size = (std::uint64_t)content.size();
            rec.mtime = file_mtime_count(entry.path());
            rec.document_id = id;
            file_records_[rel] = rec;
            append_file_record_locked(rec);
        }
    }

    // Удалённые с диска файлы: если был в file_records_, но не встретился в обходе — снимаем.
    if (cfg_.index.incremental) {
        std::vector<std::string> to_remove;
        for (const auto& kv : file_records_) {
            if (std::find(seen_paths.begin(), seen_paths.end(), kv.first) == seen_paths.end()) {
                to_remove.push_back(kv.first);
            }
        }
        for (const auto& p : to_remove) {
            auto it2 = file_records_.find(p);
            if (it2 == file_records_.end()) continue;
            remove_document_locked(it2->second.document_id);
            file_records_.erase(it2);
            need_hnsw_rebuild = true;
            spdlog::info("[Rag] removed missing file {}", p);
        }
    }

    // Один раз пересобираем HNSW, если были удаления/замены.
    if (need_hnsw_rebuild) {
        rebuild_hnsw_locked();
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
    cfg_.index.sources.exclude_globs = excludes;
    auto stats = index_directory(m_working_dir.ToUtf8());
    spdlog::info("[Rag] index_project: {} files indexed, {} chunks, {} bytes",
                 stats.file_count, stats.chunk_count, stats.byte_count);
    save_index();
    spdlog::warn("[Rag] save_index finish {}", m_working_dir.ToUtf8());
    return stats;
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
    spdlog::debug("[Rag] init_hnsw: dim={} max_elements={} M={} ef_construction={}",
                  dim, hnsw_max_elements_, cfg_.index.hnsw.M, cfg_.index.hnsw.ef_construction);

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
    if (saved_chunk_count_ >= chunks_.size()) return;  // нечего дописывать

    std::error_code ec;
    std::filesystem::create_directories(cfg_.index.dir, ec);
    if (ec) {
        spdlog::warn("[Rag] cannot create index dir {}: {}", cfg_.index.dir, ec.message());
        return;
    }

    const std::filesystem::path chunks_path =
        std::filesystem::path(cfg_.index.dir) / "chunks.bin";

    spdlog::info("[Rag] save_index: appending {} new chunk(s) to {} (saved={} -> {})",
                 chunks_.size() - saved_chunk_count_, chunks_path.string(), saved_chunk_count_, chunks_.size());

    std::ofstream out(chunks_path, std::ios::binary | std::ios::app);
    if (!out) {
        spdlog::warn("[Rag] cannot open {} for append", chunks_path.string());
        return;
    }

    const size_t start = saved_chunk_count_;
    const size_t total = chunks_.size();

    for (size_t i = start; i < total; ++i) {
        const auto& ch = chunks_[i];

        const uint32_t fn_len = (uint32_t)ch.filename.size();
        const uint32_t tx_len = (uint32_t)ch.text.size();
        const uint32_t em_len = (uint32_t)ch.embedding.size();
        const uint32_t rec_size =
            4 + 4                       // doc_id, chunk_index
          + 4 + 4                       // line_start, line_end
          + 4 + fn_len
          + 4 + tx_len
          + 4 + em_len * 4;

        out.write(reinterpret_cast<const char*>(&kChunkRecordMagic), 4);
        out.write(reinterpret_cast<const char*>(&rec_size), 4);

        out.write(reinterpret_cast<const char*>(&ch.document_id), 4);
        uint32_t ci32 = (uint32_t)ch.chunk_index;
        out.write(reinterpret_cast<const char*>(&ci32), 4);

        int32_t ls = (int32_t)ch.line_start;
        int32_t le = (int32_t)ch.line_end;
        out.write(reinterpret_cast<const char*>(&ls), 4);
        out.write(reinterpret_cast<const char*>(&le), 4);

        out.write(reinterpret_cast<const char*>(&fn_len), 4);
        out.write(ch.filename.data(), fn_len);

        out.write(reinterpret_cast<const char*>(&tx_len), 4);
        out.write(ch.text.data(), tx_len);

        out.write(reinterpret_cast<const char*>(&em_len), 4);
        out.write(reinterpret_cast<const char*>(ch.embedding.data()),
                  (std::streamsize)em_len * 4);

        if (!out) {
            spdlog::warn("[Rag] write failed at chunk {} ({})", i, chunks_path.string());
            // Откатываем счётчик — этот чанк не считается сохранённым.
            saved_chunk_count_ = i;
            return;
        }
    }

    out.flush();
    saved_chunk_count_ = total;
    spdlog::info("[Rag] appended {} chunks (total {}) to {}",
                 total - start, total, chunks_path.string());
}

// write_chunk_record: сериализует один IndexedChunk в chunks.bin-формат.
void RagSystem::write_chunk_record(std::ostream& out, const IndexedChunk& ch) {
    const uint32_t fn_len = (uint32_t)ch.filename.size();
    const uint32_t tx_len = (uint32_t)ch.text.size();
    const uint32_t em_len = (uint32_t)ch.embedding.size();
    const uint32_t rec_size =
        4 + 4 + 4 + 4 + 4 + fn_len + 4 + tx_len + 4 + em_len * 4;

    out.write(reinterpret_cast<const char*>(&kChunkRecordMagic), 4);
    out.write(reinterpret_cast<const char*>(&rec_size), 4);

    out.write(reinterpret_cast<const char*>(&ch.document_id), 4);
    uint32_t ci32 = (uint32_t)ch.chunk_index;
    out.write(reinterpret_cast<const char*>(&ci32), 4);

    int32_t ls = (int32_t)ch.line_start;
    int32_t le = (int32_t)ch.line_end;
    out.write(reinterpret_cast<const char*>(&ls), 4);
    out.write(reinterpret_cast<const char*>(&le), 4);

    out.write(reinterpret_cast<const char*>(&fn_len), 4);
    out.write(ch.filename.data(), fn_len);
    out.write(reinterpret_cast<const char*>(&tx_len), 4);
    out.write(ch.text.data(), tx_len);

    out.write(reinterpret_cast<const char*>(&em_len), 4);
    out.write(reinterpret_cast<const char*>(ch.embedding.data()),
              (std::streamsize)em_len * 4);
}

// write_file_record: сериализует один FileRecord в files.bin-формат.
void RagSystem::write_file_record(std::ostream& out, const FileRecord& rec) {
    const uint32_t path_len = (uint32_t)rec.path.size();
    const uint32_t rec_size = 4 + path_len + 8 + 8 + 4;

    out.write(reinterpret_cast<const char*>(&kFileRecordMagic), 4);
    out.write(reinterpret_cast<const char*>(&rec_size), 4);
    out.write(reinterpret_cast<const char*>(&path_len), 4);
    out.write(rec.path.data(), path_len);
    out.write(reinterpret_cast<const char*>(&rec.mtime), 8);
    out.write(reinterpret_cast<const char*>(&rec.size), 8);
    out.write(reinterpret_cast<const char*>(&rec.document_id), 4);
}

// atomic_replace: атомарно перезаписывает tmp -> target.
// POSIX: rename атомарен. Windows: цель может существовать — пробуем remove+rename.
static bool atomic_replace(const std::filesystem::path& tmp,
                           const std::filesystem::path& target) {
    std::error_code ec;
    std::filesystem::rename(tmp, target, ec);
    if (!ec) return true;

    // Windows-путь: цель существует — удаляем и пробуем снова.
    ec.clear();
    std::filesystem::remove(target, ec);
    ec.clear();
    std::filesystem::rename(tmp, target, ec);
    return !ec;
}

// compact_index: перезаписать chunks.bin и files.bin только актуальными данными.
// Возвращает true, если сжатие выполнено. Потокобезопасно (под mutex_).
bool RagSystem::compact_index() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return compact_index_locked();
}

bool RagSystem::compact_index_locked() {
    if (!cfg_.enabled) return false;

    std::error_code ec;
    std::filesystem::create_directories(cfg_.index.dir, ec);
    if (ec) {
        spdlog::warn("[Rag] compaction: cannot create {}: {}",
                     cfg_.index.dir, ec.message());
        return false;
    }

    const std::filesystem::path dir = cfg_.index.dir;

    // ---- chunks.bin ----
    {
        const auto target = dir / "chunks.bin";
        const auto tmp    = dir / "chunks.bin.tmp";

        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) {
                spdlog::warn("[Rag] compaction: cannot write {}", tmp.string());
                return false;
            }
            for (const auto& ch : chunks_) write_chunk_record(out, ch);
            out.flush();
            if (!out) {
                out.close();
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }

        if (!atomic_replace(tmp, target)) {
            spdlog::warn("[Rag] compaction: replace chunks.bin failed");
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }

    // ---- files.bin ----
    {
        const auto target = dir / "files.bin";
        const auto tmp    = dir / "files.bin.tmp";

        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) {
                spdlog::warn("[Rag] compaction: cannot write {}", tmp.string());
                return false;
            }
            for (const auto& kv : file_records_) write_file_record(out, kv.second);
            out.flush();
            if (!out) {
                out.close();
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }

        if (!atomic_replace(tmp, target)) {
            spdlog::warn("[Rag] compaction: replace files.bin failed");
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }

    saved_chunk_count_  = chunks_.size();
    loaded_record_count_ = chunks_.size();

    spdlog::info("[Rag] compacted index: {} live chunks, {} tracked files",
                 chunks_.size(), file_records_.size());
    return true;
}

void RagSystem::load_index() {
    if (!cfg_.enabled) {
        chunks_.clear();
        keyword_docs_.clear();
        next_doc_id_ = 1;
        saved_chunk_count_ = 0;
        spdlog::info("[Rag] load_index: disabled — clearing state");
        return;
    }

    const std::filesystem::path path =
        std::filesystem::path(cfg_.index.dir) / "chunks.bin";

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        spdlog::info("[Rag] load_index: no persisted chunks.bin at {} — starting fresh", path.string());
        return;
    }

    chunks_.clear();
    keyword_docs_.clear();
    next_doc_id_ = 1;
    saved_chunk_count_ = 0;
    spdlog::info("[Rag] load_index: clearing state before read of {}", path.string());
    size_t records_read = 0;

    std::vector<char> buf;

    while (true) {
        uint32_t magic = 0, rec_size = 0;
        in.read(reinterpret_cast<char*>(&magic), 4);
        if (!in) { spdlog::warn("[Rag] load_index: chunks.bin read error at {} bytes", records_read*8); break; }
        if (magic != kChunkRecordMagic) {
            spdlog::warn("[Rag] load_index: BAD magic 0x{:08x} at record #{}", (unsigned)magic, records_read);
            break;
        }
        in.read(reinterpret_cast<char*>(&rec_size), 4);
        if (!in) break;
        if (rec_size > 256u * 1024u * 1024u) { spdlog::warn("[Rag] load_index: record #{} size {} too big", records_read, rec_size); break; }
        spdlog::debug("[Rag] load_index: record #{} size {} bytes", records_read, rec_size);

        buf.resize(rec_size);
        in.read(buf.data(), (std::streamsize)rec_size);
        if (in.gcount() != (std::streamsize)rec_size) { spdlog::warn("[Rag] load_index: record #{} truncated, read {} of {}", records_read, in.gcount(), rec_size); break; }

        ++records_read;

        // Разбор payload.
        size_t p = 0;
        auto need = [&](size_t n) { return p + n <= buf.size(); };
        auto read_u32 = [&]() { uint32_t v = 0; std::memcpy(&v, buf.data() + p, 4); p += 4; return v; };
        auto read_i32 = [&]() { int32_t  v = 0; std::memcpy(&v, buf.data() + p, 4); p += 4; return v; };

        IndexedChunk ch;
        if (!need(4 + 4 + 4 + 4)) { spdlog::warn("[Rag] load_index: record #{} header truncated", records_read); break; }
        ch.document_id = read_u32();
        ch.chunk_index = (size_t)read_u32();
        ch.line_start  = read_i32();
        ch.line_end    = read_i32();

        if (!need(4)) { spdlog::warn("[Rag] load_index: record #{} fn_len missing", records_read); break; }
        uint32_t fn_len = read_u32();
        if (!need(fn_len)) { spdlog::warn("[Rag] load_index: record #{} fn_len {} exceeds buffer", records_read, fn_len); break; }
        ch.filename.assign(buf.data() + p, fn_len);
        p += fn_len;

        if (!need(4)) { spdlog::warn("[Rag] load_index: record #{} tx_len missing", records_read); break; }
        uint32_t tx_len = read_u32();
        if (!need(tx_len)) { spdlog::warn("[Rag] load_index: record #{} tx_len {} exceeds buffer", records_read, tx_len); break; }
        ch.text.assign(buf.data() + p, tx_len);
        p += tx_len;

        if (!need(4)) { spdlog::warn("[Rag] load_index: record #{} em_len missing", records_read); break; }
        uint32_t em_len = read_u32();
        if (!need((size_t)em_len * 4)) { spdlog::warn("[Rag] load_index: record #{} embedding {} floats exceeds buffer", records_read, em_len); break; }
        ch.embedding.resize(em_len);
        if (em_len) std::memcpy(ch.embedding.data(), buf.data() + p, (size_t)em_len * 4);
        p += (size_t)em_len * 4;

        spdlog::debug("[Rag] load_index: record #{} doc_id={} chunk={} text={} emb={}", records_read, ch.document_id, ch.chunk_index, ch.text.size(), em_len);

        if (ch.document_id >= next_doc_id_) next_doc_id_ = ch.document_id + 1;
        chunks_.push_back(std::move(ch));
    }

    saved_chunk_count_ = chunks_.size();
    loaded_record_count_ = records_read;

    // Восстанавливаем мета-карту файлов (для инкрементальной индексации).
    // Старая запись для пути перезаписывается новой — при загрузке берём последнюю.
    file_records_.clear();
    {
        std::filesystem::path fpath =
            std::filesystem::path(cfg_.index.dir) / "files.bin";
        std::ifstream fin(fpath, std::ios::binary);
        if (fin) {
            spdlog::info("[Rag] load_index: reading file metadata from {}", fpath.string());
            std::vector<char> buf;
            size_t files_read = 0;
            while (true) {
                uint32_t magic = 0, rec_size = 0;
                fin.read(reinterpret_cast<char*>(&magic), 4);
                if (!fin || magic != kFileRecordMagic) break;
                fin.read(reinterpret_cast<char*>(&rec_size), 4);
                if (!fin) break;
                if (rec_size > 16u * 1024u * 1024u) { spdlog::warn("[Rag] load_index: files.bin record #{} size {} too big", files_read, rec_size); break; }

                buf.resize(rec_size);
                fin.read(buf.data(), (std::streamsize)rec_size);
                if (fin.gcount() != (std::streamsize)rec_size) { spdlog::warn("[Rag] load_index: files.bin record #{} truncated", files_read); break; }

                size_t p = 0;
                auto read_u32 = [&]() { uint32_t v = 0; std::memcpy(&v, buf.data() + p, 4); p += 4; return v; };
                auto read_u64 = [&]() { uint64_t v = 0; std::memcpy(&v, buf.data() + p, 8); p += 8; return v; };

                if (p + 4 > buf.size()) break;
                uint32_t plen = read_u32();
                if (p + plen + 8 + 8 + 4 > buf.size()) break;

                FileRecord rec;
                rec.path.assign(buf.data() + p, plen); p += plen;
                rec.mtime = read_u64();
                rec.size  = read_u64();
                rec.document_id = read_u32();

                spdlog::debug("[Rag] load_index: file rec #{} path={} doc_id={} size={}", files_read, rec.path, rec.document_id, rec.size);
                file_records_[rec.path] = std::move(rec);
                ++files_read;
            }
            spdlog::info("[Rag] load_index: read {} file records", file_records_.size());
        } else {
            spdlog::debug("[Rag] load_index: files.bin not found");
        }
    }

    // Пересборка keyword-индекса.
    spdlog::info("[Rag] load_index: rebuilding keyword index for {} chunks", chunks_.size());
    for (const auto& ch : chunks_) {
        for (auto& t : tokenize(ch.text)) {
            if (t.size() < 2) continue;
            if (stopwords().count(t)) continue;
            keyword_docs_[t].push_back(ch.document_id);
        }
    }
    spdlog::info("[Rag] load_index: keyword index built: {} terms", keyword_docs_.size());

    // Пересборка HNSW из сохранённых эмбеддингов.
    const size_t dim = chunks_.empty() ? 0 : chunks_[0].embedding.size();
    spdlog::info("[Rag] load_index: dim={} chunks={} saved={}", dim, chunks_.size(), saved_chunk_count_);
    if (dim > 0) {
        spdlog::info("[Rag] load_index: rebuilding HNSW with dim={}", dim);
        init_hnsw(dim);
        if (hnsw_index_) {
            spdlog::info("[Rag] load_index: HNSW capacity={} adding {} points", hnsw_index_->getMaxElements(), chunks_.size());
            for (size_t i = 0; i < chunks_.size(); ++i) {
                const auto& e = chunks_[i].embedding;
                if (e.size() != dim) { spdlog::warn("[Rag] load_index: chunk {} emb dim {} != {} — skipped", i, e.size(), dim); continue; }
                if (hnsw_index_->getCurrentElementCount() >= hnsw_index_->getMaxElements()) {
                    spdlog::warn("[Rag] load_index: HNSW full at point {} ({} of {})", i, hnsw_index_->getCurrentElementCount(), hnsw_index_->getMaxElements());
                    hnsw_max_elements_ = std::max<size_t>(
                        hnsw_max_elements_ * 2,
                        hnsw_index_->getCurrentElementCount() + 256);
                    hnsw_index_->resizeIndex(hnsw_max_elements_);
                }
                try {
                    (void)hnsw_index_->addPoint(e.data(), (hnswlib::labeltype)i);
                    spdlog::debug("[Rag] load_index: added point {} (HNSW now {} elements)", i, hnsw_index_->getCurrentElementCount());
                } catch (const std::exception& ex) {
                    spdlog::warn("[Rag] load_index: HNSW addPoint failed at point {}: {}", i, ex.what());
                }
            }
            hnsw_index_->setEf(cfg_.index.hnsw.ef_search);
            spdlog::info("[Rag] load_index: HNSW built with {} elements", hnsw_index_->getCurrentElementCount());
        }
    }

    spdlog::info("[Rag] loaded {} chunks from {} (saved={} physical={})",
                 chunks_.size(), path.string(), saved_chunk_count_, loaded_record_count_);

    // Автокомпактификация: если физ. записей много относительно живых чанков
    // (из-за устаревших версий от инкрементной индексации) — схлопываем журнал.
    if (cfg_.enabled &&
        loaded_record_count_ >= kCompactMinRecords &&
        (double)loaded_record_count_ > (double)chunks_.size() * kCompactThreshold) {
        spdlog::info("[Rag] compaction triggered: {} physical -> {} live (ratio {:.2f})",
                     loaded_record_count_, chunks_.size(),
                     (double)loaded_record_count_ / (double)chunks_.size());
        compact_index_locked();
    }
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
    saved_chunk_count_ = 0;
    spdlog::info("[Rag] index cleared");
}

// ---------------------------------------------------------------------------
// Remote embeddings (Ollama / OpenAI-compatible)
// ---------------------------------------------------------------------------

// Strip non-UTF-8 bytes so the LLM embed endpoint always receives valid UTF-8.
// Raw binary/UTF-16 content (e.g. byte 0xD1) makes the server reject the request.
static std::string strip_non_utf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (static_cast<unsigned char>(c) > 0x7F) continue; // drop high bytes
        out += c;
    }
    return out;
}

std::vector<float> remote_embed(const std::string& text,
                                const RagSystem::EmbedderConfig& e) {
    std::string input = strip_non_utf8(text);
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

    // Ollama: { "embeddings": [[...]] } or { "embedding": [...] }
    try {
        std::vector<float> out;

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
    } catch (const std::exception& ex) {
        // LLM returned malformed/invalid UTF-8 (e.g. byte 0xD1) — fall back to
        // deterministic hashing so indexing never crashes.
        spdlog::warn("[Rag] embed response malformed: {} -> hashed fallback", ex.what());
        return std::vector<float>(384, 0.0f);
    }

    return {};
}

} // namespace SHam