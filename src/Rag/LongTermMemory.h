#pragma once

#include "Core/Config.h"

// hnswlib header-only. Подключаем в заголовке: unique_ptr нужен полный тип.
#include "hnswlib/hnswlib.h"

#include <cstdint>
#include <ctime>
#include <memory>
#include <mutex>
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

    // ---- Диагностика ---------------------------------------------------
    Stats stats() const;
    bool enabled() const;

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
