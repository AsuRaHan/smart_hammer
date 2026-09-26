#pragma once

#include "Core/Config.h"
#include "Core/System.h"

// hnswlib header-only; подключаем в заголовке, чтобы unique_ptr<HierarchicalNSW>
// и SpaceInterface имели полный тип, а namespace был глобальным hnswlib.
#include "hnswlib/hnswlib.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <ostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam {

class RagSystem final : public Core::System {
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
        bool incremental = true;  // true — index_directory пропускает файлы с неизменным mtime+size
    };

    // Мета-карта файлов для инкрементальной индексации: mtime/size/doc_id.
    struct FileRecord {
        std::string path;              // относительный путь (как в filename чанка)
        std::uint64_t mtime = 0;       // file_time_type::time_since_epoch().count()
        std::uint64_t size = 0;
        std::uint32_t document_id = 0; // чанки с этим doc_id принадлежат файлу
    };

    std::unordered_map<std::string, FileRecord> file_records_;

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

    std::string_view Name() const override { return "rag"; }

    // Configuration ------------------------------------------------------
    bool enabled() const;
    const IndexConfig& index_config() const;
    void set_index_config(const IndexConfig& cfg);

    // Embedding provider -------------------------------------------------
    EmbedderMode embedder_mode() const;
    std::vector<float> embed(const std::string& text) const;

    // Ingestion ----------------------------------------------------------
    DocumentId add_document(const std::string& filename, const std::string& content);
    CorpusStats index_directory(const std::string& root_path);
    // Индексирует корень рабочей директории с дефолтными exclude-globs
    // (build/**, .git/**, external/**, data/**).
    CorpusStats index_project();

    // Maintenance ---------------------------------------------------------
    // Перезаписать chunks.bin и files.bin только актуальными данными
    // (схлопнуть append-журнал в снимок). Возвращает true, если сжато.
    bool compact_index();

    // Search -------------------------------------------------------------
    std::vector<SearchResult> search(const std::string& query,
                                     int top_k = 0,
                                     bool with_meta = true) const;

    // Diagnostics --------------------------------------------------------
    CorpusStats stats() const;
    void clear();

private:
    struct IndexedChunk {
        DocumentId document_id = 0;
        size_t chunk_index = 0;
        std::string text;
        std::string filename;
        int line_start = 0;
        int line_end = 0;
        std::vector<float> embedding;
    };

    void load_index();
    void save_index();
    void build_keyword_index();

    // HNSW helpers
    void init_hnsw(size_t dim);
    void reset_hnsw();

    // Incremental indexing helpers (declared here — defined in RagSystem.cpp)
    void remove_document_locked(std::uint32_t doc_id);
    bool file_changed(const std::filesystem::path& full,
                      const std::string& rel,
                      std::uint64_t& out_mtime,
                      std::uint64_t& out_size) const;
    void rebuild_hnsw_locked();
    void append_file_record_locked(const FileRecord& rec);

    static void write_chunk_record(std::ostream& out, const IndexedChunk& ch);
    static void write_file_record(std::ostream& out, const FileRecord& rec);

    // Compaction (internal, assumes mutex_ held)
    bool compact_index_locked();

    // Parsers
    std::vector<std::string> parse_syntax(const std::string& filename,
                                          const std::string& content) const;
    std::vector<std::string> parse_markdown(const std::string& content) const;
    std::vector<std::string> chunk(const std::string& content,
                                   const ChunkingConfig& cfg) const;

    RagConfig cfg_;
    Core::WorkingDirectory m_working_dir;
    mutable std::recursive_mutex mutex_;

    // Indices
    std::vector<IndexedChunk> chunks_;
    std::unordered_map<std::string, std::vector<DocumentId>> keyword_docs_;
    mutable std::unordered_map<std::string, std::vector<float>> embed_cache_;

    DocumentId next_doc_id_ = 1;

    // Инкрементальная индексация
    static constexpr double kCompactThreshold = 2.0;      // физ. записей / живых > 2 => сжимать
    static constexpr size_t kCompactMinRecords = 200;     // не дёргаться на мелочи
    size_t loaded_record_count_ = 0;                       // записей реально прочитано из chunks.bin

    // HNSW (hnswlib)
    std::unique_ptr<hnswlib::SpaceInterface<float>> hnsw_space_;
    std::unique_ptr<hnswlib::HierarchicalNSW<float>> hnsw_index_;
    size_t hnsw_dim_ = 0;
    size_t hnsw_max_elements_ = 1024;

    size_t saved_chunk_count_ = 0;  // сколько чанков уже записано в chunks.bin
};

// Forward declaration for the remote embedder implementation in RagSystem.cpp
std::vector<float> remote_embed(const std::string& text,
                                const RagSystem::EmbedderConfig& e);

} // namespace SHam