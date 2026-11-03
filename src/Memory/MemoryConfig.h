#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "MemoryEntry.h"

namespace SHam::Memory {

struct EmbedderConfig {
    enum class Mode { kRemote, kNone };

    Mode mode = Mode::kRemote;
    std::string base_url = "http://127.0.0.1:11434/v1";
    std::string api_key;
    std::string model = "nomic-embed-text";
    int timeout_sec = 60;
};

struct HnswConfig {
    int M = 16;
    int ef_construction = 200;
    int ef_search = 64;
};

struct HybridConfig {
    bool enabled = true;
    double keyword_weight = 0.30;
};

struct CompactionConfig {
    std::size_t min_records = 200;
    double ratio = 2.0;
};

struct MemoryConfig {
    std::string dir = "data/ltm";
    bool enabled = true;

    EmbedderConfig embedder;
    HnswConfig hnsw;
    HybridConfig hybrid;
    CompactionConfig compaction;

    // Максимум символов в одной заметке.
    std::size_t max_memory_bytes = 4096;

    // Категория по умолчанию.
    std::string default_category = "general";

    // Сколько результатов вернуть из recall(), если top_k <= 0.
    int recall_k = 5;
};

} // namespace SHam::Memory