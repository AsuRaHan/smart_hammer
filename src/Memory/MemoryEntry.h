#pragma once

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam::Memory {

using MemoryId = std::uint32_t;
static constexpr MemoryId kInvalidMemoryId = 0;

enum class LinkType : std::uint8_t {
    kReference,      // from -> with (связана с)
    kDependency,     // from depends on from -> to (зависит от)
    kRequiredBy      // from -> to requires from (требуется для)
};

// Единица памяти — то, что видит потребитель (инструмент, агент, UI).
struct Entry {
    MemoryId id = kInvalidMemoryId;
    std::string text;               // текст заметки (без timestamp-префикса)
    std::string category;           // категория (todo, refactor, hint, general...)
    std::time_t created_at = 0;     // unix time создания
    std::time_t updated_at = 0;     // unix времени последнего изменения
    float score = 0.0f;             // гибридный score при поиске

    std::vector<std::string> tags;               // теги (множественные)
    std::vector<MemoryId> references;            // ссылки на другие заметки
    std::vector<MemoryId> dependencies;          // зависит от этих заметок
    std::vector<MemoryId> required_by;           // требуется для этих заметок

    std::string status = "active";               // active, completed, archived
    std::string priority = "medium";             // low, medium, high, critical
    std::string source = "manual";               // manual, auto, error, build, commit
    std::string project;                         // проект
    std::string branch;                          // git-ветка
    std::string commit_hash;                     // git-коммит
};

// Внутренняя запись в хранилище ( persistence + индекс ).
struct Record {
    MemoryId id = kInvalidMemoryId;
    std::int64_t created_at = 0;
    std::int64_t updated_at = 0;
    std::string category;
    std::string text;
    std::vector<float> embedding;

    std::vector<std::string> tags;
    std::vector<MemoryId> references;
    std::vector<MemoryId> dependencies;
    std::vector<MemoryId> required_by;

    std::string status = "active";
    std::string priority = "medium";
    std::string source = "manual";
    std::string project;
    std::string branch;
    std::string commit_hash;
};

// Результат поиска в индексе.
struct SearchHit {
    MemoryId id = kInvalidMemoryId;
    float score = 0.0f;
    std::string matched_category;   // категория записи, по которой совпало
};

// Статистика.
struct Stats {
    std::size_t memory_count = 0;     // живых записей
    std::size_t physical_records = 0; // включая удалённые/устаревшие в файле
    std::size_t byte_count = 0;       // суммарная длина текстов
    std::size_t category_count = 0;
};

struct DetailedStats {
    std::size_t total_count = 0;
    std::size_t active_count = 0;
    std::size_t completed_count = 0;
    std::size_t archived_count = 0;
    std::unordered_map<std::string, std::size_t> category_count;
    std::unordered_map<std::string, std::size_t> priority_count;
    std::unordered_map<std::string, std::size_t> source_count;
    std::size_t total_byte_count = 0;
};

// Статусы, приоритеты, источники — константы для удобства.
namespace Status {
inline const char* kActive    = "active";
inline const char* kCompleted = "completed";
inline const char* kArchived  = "archived";
} // namespace Status

namespace Priority {
inline const char* kLow      = "low";
inline const char* kMedium   = "medium";
inline const char* kHigh     = "high";
inline const char* kCritical = "critical";
} // namespace Priority

namespace Source {
inline const char* kManual = "manual";
inline const char* kAuto   = "auto";
inline const char* kError  = "error";
inline const char* kBuild  = "build";
inline const char* kCommit = "commit";
} // namespace Source

} // namespace SHam::Memory