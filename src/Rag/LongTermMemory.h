#pragma once

#include "Core/Config.h"

// hnswlib header-only. Подключаем в заголовке: unique_ptr нужен полный тип.
#include "hnswlib/hnswlib.h"

#include <cstdint>
#include <ctime>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam {

/**
 * @brief Долговременная память агента.
 *
 * Хранит короткие текстовые заметки с эмбеддингами в отдельном HNSW-индексе
 * и keyword-индексе. Не зависит от RagSystem (не читает файлы, не парсит
 * код, не чанкует) — это самостоятельный компонент для запоминания
 * произвольных фраз пользователя.
 *
 * Каждая запись — атомарная единица: одна заметка = одна запись, без
 * разбиения на чанки. Размер заметки ограничен Config::max_memory_bytes.
 *
 * Потокобезопасен: все публичные методы берут mutex_. Поиск и запись
 * сериализуются.
 *
 * Хранение: append-only лог в <dir>/memory.bin. Забывание и/или превышение
 * порога «физических vs живых» записей триггерит полную перезапись файла
 * (компактификацию), поэтому файл не пухнет бесконечно.
 */
class LongTermMemory {
public:
    using MemoryId = std::uint32_t;

    enum class EmbedderMode { kRemote, kNone };

    struct EmbedderConfig {
        EmbedderMode mode = EmbedderMode::kRemote;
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

    struct Config {
        std::string dir = "data/ltm";
        bool enabled = true;

        EmbedderConfig embedder;
        HnswConfig hnsw;
        HybridConfig hybrid;

        // Максимум символов в одной заметке. Более длинные remember()
        // отклоняет (возвращает 0).
        std::size_t max_memory_bytes = 4096;

        // Категория по умолчанию, если remember() вызван без явной.
        std::string default_category = "general";

        // Сколько результатов вернуть из recall(), если top_k <= 0.
        int recall_k = 5;

        // Порог компактификации: если физических записей в файле больше,
        // чем max(min_records, live_count * ratio) — перезаписать файл.
        std::size_t compact_min_records = 200;
        double compact_ratio = 2.0;
    };

    struct Entry {
        MemoryId id = 0;
        std::string text;             // без timestamp-префикса
        std::string category;
        std::time_t created_at = 0;
        float score = 0.0f;           // гибридный score
        
        // --- Расширенные метаданные ---
        std::vector<std::string> tags;                  // теги для фильтрации
        std::vector<MemoryId> references;               // ссылки на другие заметки
        std::vector<MemoryId> dependencies;             // зависит от этих заметок
        std::vector<MemoryId> required_by;             // требуется для этих заметок
        std::string status = "active";                  // active, completed, archived
        std::string priority = "medium";                // low, medium, high, critical
        std::string source = "manual";                  // manual, auto, error, build, commit
        std::string project;                            // проект
        std::string branch;                             // git ветка
        std::string commit_hash;                        // git коммит
    };

    struct Stats {
        std::size_t memory_count    = 0;   // живых записей
        std::size_t physical_records = 0;  // включая устаревшие в файле
        std::size_t byte_count      = 0;   // суммарная длина текстов
        std::size_t category_count  = 0;
    };

    LongTermMemory();
    explicit LongTermMemory(const Config& cfg);
    ~LongTermMemory();

    LongTermMemory(const LongTermMemory&)            = delete;
    LongTermMemory& operator=(const LongTermMemory&) = delete;

    // ---- Запись --------------------------------------------------------
    // Сохранить заметку. Пустая строка или text.size() > max_memory_bytes
    // → возвращает 0 (не записано). Категория нормализуется (alnum, _, -).
    MemoryId remember(const std::string& text,
                      const std::string& category = "");

    // Забыть одну запись по id.
    bool forget(MemoryId id);

    // Забыть все записи указанной категории. Возвращает число удалённых.
    std::size_t forget_category(const std::string& category);

    // Стереть всю память (включая файл на диске).
    void clear();

    // ---- Чтение --------------------------------------------------------
    // Найти top_k релевантных записей. Если category непустая — только из
    // этой категории. Возвращает отсортированный по score список.
    std::vector<Entry> recall(const std::string& query,
                              int top_k = 0,
                              const std::string& category = "") const;
    
    // Найти заметку по ID (для редактирования/удаления)
    std::optional<Entry> get_by_id(MemoryId id) const;
    
    // Фильтр по статусу
    std::vector<Entry> recall_status(const std::string& query,
                                     int top_k,
                                     const std::string& status_filter = "") const;
    
    // Фильтр по приоритету (возвращает все заметки с приоритетом >= указанного)
    std::vector<Entry> recall_priority(const std::string& query,
                                       int top_k,
                                       const std::string& min_priority = "low") const;
    
    // Фильтр по тегам (должны содержать ВСЕ указанные теги)
    std::vector<Entry> recall_tags(const std::string& query,
                                   int top_k,
                                   const std::vector<std::string>& required_tags) const;
    
    // Фильтр по ссылкам (найти заметки, которые ссылаются на id)
    std::vector<Entry> recall_referenced(MemoryId id,
                                         int top_k = 0,
                                         const std::string& category = "") const;
    
    // Фильтр по зависимостям (заметки, которые зависят от id)
    std::vector<Entry> recall_dependents(MemoryId id,
                                         int top_k = 0,
                                         const std::string& category = "") const;
    
    // ---- Удаление -------------------------------------------------------
    // Удалить заметку и все зависимости (каскадное удаление)
    bool forget_with_dependencies(MemoryId id);
    
    // ---- Редактирование -------------------------------------------------
    // Обновить существующую заметку. Возвращает true если обновлено.
    bool update(MemoryId id, const std::string& text,
                const std::string& category = "",
                const std::vector<std::string>& tags = {},
                const std::vector<MemoryId>& references = {},
                const std::vector<MemoryId>& dependencies = {},
                const std::vector<MemoryId>& required_by = {},
                const std::string& status = "",
                const std::string& priority = "",
                const std::string& source = "",
                const std::string& project = "",
                const std::string& branch = "",
                const std::string& commit_hash = "");
    
    // Обновить только метаданные (без изменения текста)
    bool update_metadata(MemoryId id,
                        const std::vector<std::string>& tags = {},
                        const std::vector<MemoryId>& references = {},
                        const std::vector<MemoryId>& dependencies = {},
                        const std::vector<MemoryId>& required_by = {},
                        const std::string& status = "",
                        const std::string& priority = "",
                        const std::string& source = "",
                        const std::string& project = "",
                        const std::string& branch = "",
                        const std::string& commit_hash = "");
    
    // ---- Статистика ----------------------------------------------------
    Stats stats() const;
    bool enabled() const;
    
    // Детальная статистика по категориям и статусам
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
    DetailedStats detailed_stats() const;

    // ---- Конфиг / сохранение -------------------------------------------
    const Config& config() const;
    void set_config(const Config& cfg);

    // Принудительное сохранение в файл. remember()/forget() уже вызывают
    // это автоматически; метод нужен, если вы меняли конфиг вручную.
    void save();

    // Принудительная компактификация: перезапись файла только живыми
    // записями. Возвращает true, если что-то записано.
    bool compact();

private:
    // Внутренняя запись (то, что реально живёт в памяти и в файле).
    struct Record {
        MemoryId id = 0;
        std::int64_t created_at = 0;      // unix time
        std::string category;
        std::string text;
        std::vector<float> embedding;
        
        // --- Расширенные метаданные ---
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

    // --- persistence ---
    void load();
    bool rewrite_all_locked();            // полная перезапись memory.bin
    void append_record_locked(const Record& rec);
    bool maybe_compact_locked();
    std::filesystem::path resolve_dir() const;

    // --- HNSW ---
    void init_hnsw(std::size_t dim);
    void reset_hnsw();
    void rebuild_hnsw_locked();

    // --- embedding ---
    std::vector<float> embed_text(const std::string& text) const;
    std::vector<float> remote_embed(const std::string& text) const;

    // --- helpers ---
    static std::vector<float> l2_normalize(std::vector<float> v);
    static std::string normalize_category(const std::string& cat);
    static std::vector<std::string> tokenize(const std::string& s);
    static bool is_stopword(const std::string& t);
    static std::uint32_t hash_string(const std::string& s);

    Config cfg_;
    mutable std::mutex mutex_;

    MemoryId next_id_ = 1;
    std::size_t physical_records_ = 0;    // сколько записей в файле (включая мёртвые)

    std::vector<Record> records_;
    std::unordered_map<std::string, std::vector<MemoryId>> keyword_index_;
    mutable std::unordered_map<std::uint32_t, std::vector<float>> embed_cache_;

    std::unique_ptr<hnswlib::SpaceInterface<float>> hnsw_space_;
    std::unique_ptr<hnswlib::HierarchicalNSW<float>> hnsw_index_;
    std::size_t hnsw_dim_ = 0;
    std::size_t hnsw_max_elements_ = 1024;
};

} // namespace SHam
