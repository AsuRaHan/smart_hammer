#pragma once

#include "Core/Config.h"
#include "Core/Config.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam {

/**
 * @brief Facade for the Retrieval-Augmented Generation subsystem.
 *
 * Owns and coordinates the document ingestion pipeline (syntax-aware parsing
 * with tree-sitter, markdown block parsing, chunking), the vector index
 * (hnswlib) plus a keyword index (TF-IDF), and the embedding provider
 * (remote: Ollama / OpenAI-compatible).
 *
 * The facade is intentionally single-instance and thread-safe: ingestion and
 * search are serialized through an internal mutex because hnswlib mutates its
 * internal graph on addPoint().
 */
class RagSystem {
public:
    enum class EmbedderMode { kRemote, kNone };

    struct EmbedderConfig {
        EmbedderMode mode = EmbedderMode::kRemote;
        std::string base_url = "http://127.0.0.1:11434/v1";
        std::string api_key;
        std::string model = "nomic-embed-text";
        int timeout_sec = 60;
        int batch_size = 16;
    };

    struct HnswConfig {
        int M = 16;
        int ef_construction = 200;
        int ef_search = 64;
    };

    struct ChunkingConfig {
        size_t chunk_size = 1000;
        size_t chunk_overlap = 150;
        size_t min_chunk_size = 80;
    };

    struct HybridConfig {
        bool enabled = true;
        double keyword_weight = 0.15;
    };

    struct SourceFilterConfig {
        std::vector<std::string> include_ext;
        std::vector<std::string> include_globs;
        std::vector<std::string> exclude_globs;
        size_t max_file_bytes = 1048576;
    };

    struct IndexConfig {
        std::string dir = "data/rag";
        int top_k = 4;
        HnswConfig hnsw;
        ChunkingConfig chunking;
        HybridConfig hybrid;
        SourceFilterConfig sources;
    };

    struct RagConfig {
        bool enabled = false;
        EmbedderConfig embedder;
        IndexConfig index;
    };

    using DocumentId = uint32_t;

    struct SearchResult {
        DocumentId id = 0;
        std::string chunk_text;
        float score = 0.0f;
        std::string filename;
        int line_start = 0;
        int line_end = 0;
    };

    struct CorpusStats {
        size_t file_count = 0;
        size_t chunk_count = 0;
        size_t byte_count = 0;
    };

    explicit RagSystem(const RagConfig& cfg);

    // Configuration ------------------------------------------------------
    bool enabled() const;
    const IndexConfig& index_config() const;
    void set_index_config(const IndexConfig& cfg);

    // Embedding provider -------------------------------------------------
    EmbedderMode embedder_mode() const;
    std::vector<float> embed(const std::string& text);

    // Ingestion ----------------------------------------------------------
    /**
     * @brief Parse a single in-memory document and add it to the index.
     * @return The assigned document id, or 0 on failure.
     */
    DocumentId add_document(const std::string& filename, const std::string& content);

    /**
     * @brief Discover and index files on disk according to the source filter.
     * @return Statistics about the ingested corpus.
     */
    CorpusStats index_directory(const std::string& root_path);

    // Search -------------------------------------------------------------
    /**
     * @brief Search the index for the given query.
     * @param query    Natural-language or keyword query.
     * @param top_k    Number of results (respects configured top_k if <= 0).
     * @param with_meta If true, enrich results with filename/line ranges.
     */
    std::vector<SearchResult> search(const std::string& query, int top_k = 0, bool with_meta = true) const;

    // Diagnostics --------------------------------------------------------
    CorpusStats stats() const;
    void clear();

private:
    struct IndexedChunk {
        DocumentId document_id;
        size_t chunk_index;
        std::string text;
        std::string filename;
        int line_start;
        int line_end;
        std::vector<float> embedding;
    };

    void load_index();
    void save_index();
    void build_keyword_index();

    const RagConfig& cfg_;
    mutable std::mutex mutex_;

    // Parsers
    std::shared_ptr<std::vector<std::string>> parse_syntax(const std::string& filename, const std::string& content);
    std::vector<std::string> parse_markdown(const std::string& content);
    std::vector<std::string> chunk(const std::string& content, const ChunkingConfig& cfg);

    // Indices
    std::vector<IndexedChunk> chunks_;
    std::vector<std::string> keyword_docs_;   // flattened keyword -> doc ids (space separated)
    std::unordered_map<std::string, std::vector<DocumentId>> keyword_index_;

    // Embeddings cache (bounded map keyed by text hash)
    std::unordered_map<std::string, std::vector<float>> embed_cache_;
};

} // namespace SHam
