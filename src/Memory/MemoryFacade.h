#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "ICategorizer.h"
#include "IEmbeddingProvider.h"
#include "ILifecycleManager.h"
#include "IMemory.h"
#include "IMemoryIndex.h"
#include "IMemoryLinker.h"
#include "IMemoryStorage.h"
#include "MemoryConfig.h"
#include "MemoryEntry.h"

#include "categorizer/AutoCategorizer.h"
#include "lifecycle/MemoryLifecycle.h"

#include "embedding/NullEmbeddingProvider.h"
#include "embedding/RemoteEmbeddingProvider.h"

#include "index/HnswIndex.h"
#include "linker/MemoryLinker.h"
#include "storage/AppendOnlyStorage.h"

#include <spdlog/spdlog.h>

namespace SHam::Memory {

// Реализация фасада долговременной памяти.
// Оркестрирует: storage -> index -> linker -> categorizer -> lifecycle -> embedder.
// Принцип SRP: каждый компонент отвечает за свою зону, фасад только координирует.
class MemoryFacade : public IMemory {
public:
    MemoryFacade(MemoryConfig cfg,
                 std::unique_ptr<IMemoryStorage> storage,
                 std::unique_ptr<IMemoryIndex> index,
                 std::unique_ptr<IMemoryLinker> linker,
                 std::unique_ptr<ICategorizer> categorizer,
                 std::unique_ptr<ILifecycleManager> lifecycle,
                 std::unique_ptr<IEmbeddingProvider> embedder);

    ~MemoryFacade() override;

    // ---- Запись ----
    MemoryId remember(const std::string& text,
                      const std::string& category = "") override;

    bool forget(MemoryId id) override;
    std::size_t forget_category(const std::string& category) override;
    void clear() override;

    // ---- Чтение ----
    std::vector<Entry> recall(const std::string& query,
                              int top_k = 0,
                              const std::string& category = "") const override;
    std::optional<Entry> get_by_id(MemoryId id) const override;

    std::vector<Entry> recall_status(const std::string& query,
                                     int top_k,
                                     const std::string& status_filter = "") const override;
    std::vector<Entry> recall_priority(const std::string& query,
                                       int top_k,
                                       const std::string& min_priority = "low") const override;
    std::vector<Entry> recall_tags(const std::string& query,
                                   int top_k,
                                   const std::vector<std::string>& required_tags) const override;

    // ---- Граф связей ----
    std::vector<Entry> recall_referenced(MemoryId id,
                                         int top_k = 0,
                                         const std::string& category = "") const override;
    std::vector<Entry> recall_dependents(MemoryId id,
                                         int top_k = 0,
                                         const std::string& category = "") const override;
    bool link(MemoryId from, MemoryId to, LinkType type) override;
    bool unlink(MemoryId from, MemoryId to, LinkType type) override;
    std::vector<Entry> related(MemoryId id,
                               int top_k = 0) const override;

    // ---- Редактирование ----
    bool update(MemoryId id,
                const std::string& text = "",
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
                const std::string& commit_hash = "") override;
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
                         const std::string& commit_hash = "") override;

    // ---- Жизненный цикл ----
    bool set_status(MemoryId id, const std::string& status) override;
    bool set_priority(MemoryId id, const std::string& priority) override;
    bool archive(MemoryId id) override;
    bool restore(MemoryId id) override;

    // ---- Статистика / конфиг ----
    Stats stats() const override;
    DetailedStats detailed_stats() const override;
    bool enabled() const override;
    const MemoryConfig& config() const override;
    void set_config(const MemoryConfig& cfg) override;

    // ---- Сохранение ----
    void save() override;
    bool compact() override;

private:
    Entry to_entry(const Record& rec) const;
    std::vector<Entry> hits_to_entries(const std::vector<SearchHit>& hits) const;

    bool ensure_loaded() const;

    MemoryConfig cfg_;
    mutable std::recursive_mutex mutex_;
    mutable bool loaded_ = false;

    std::unique_ptr<IMemoryStorage> storage_;
    std::unique_ptr<IMemoryIndex> index_;
    std::unique_ptr<IMemoryLinker> linker_;
    std::unique_ptr<ICategorizer> categorizer_;
    std::unique_ptr<ILifecycleManager> lifecycle_;
    std::unique_ptr<IEmbeddingProvider> embedder_;
};

} // namespace SHam::Memory