#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "MemoryConfig.h"
#include "MemoryEntry.h"

namespace SHam::Memory {

// Главный фасад долговременной памяти.
// Todas зависимости инжектируются через конструктор — DIP.
class IMemory {
public:
    using MemoryId = ::SHam::Memory::MemoryId;

    virtual ~IMemory() = default;

    // ---------- Запись ----------
    virtual MemoryId remember(const std::string& text,
                              const std::string& category = "") = 0;

    virtual bool forget(MemoryId id) = 0;

    virtual std::size_t forget_category(const std::string& category) = 0;

    virtual void clear() = 0;

    // ---------- Чтение ----------
    virtual std::vector<Entry> recall(const std::string& query,
                                      int top_k = 0,
                                      const std::string& category = "") const = 0;

    virtual std::optional<Entry> get_by_id(MemoryId id) const = 0;

    // ---------- Статус / приоритет ----------
    virtual std::vector<Entry> recall_status(const std::string& query,
                                             int top_k,
                                             const std::string& status_filter = "") const = 0;

    virtual std::vector<Entry> recall_priority(const std::string& query,
                                               int top_k,
                                               const std::string& min_priority = "low") const = 0;

    virtual std::vector<Entry> recall_tags(const std::string& query,
                                           int top_k,
                                           const std::vector<std::string>& required_tags) const = 0;

    // ---------- Граф связей ----------
    virtual std::vector<Entry> recall_referenced(MemoryId id,
                                                 int top_k = 0,
                                                 const std::string& category = "") const = 0;

    virtual std::vector<Entry> recall_dependents(MemoryId id,
                                                 int top_k = 0,
                                                 const std::string& category = "") const = 0;

    virtual bool link(MemoryId from, MemoryId to, LinkType type) = 0;
    virtual bool unlink(MemoryId from, MemoryId to, LinkType type) = 0;
    virtual std::vector<Entry> related(MemoryId id,
                                       int top_k = 0) const = 0;

    // ---------- Редактирование ----------
    virtual bool update(MemoryId id,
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
                        const std::string& commit_hash = "") = 0;

    virtual bool update_metadata(MemoryId id,
                                 const std::vector<std::string>& tags = {},
                                 const std::vector<MemoryId>& references = {},
                                 const std::vector<MemoryId>& dependencies = {},
                                 const std::vector<MemoryId>& required_by = {},
                                 const std::string& status = "",
                                 const std::string& priority = "",
                                 const std::string& source = "",
                                 const std::string& project = "",
                                 const std::string& branch = "",
                                 const std::string& commit_hash = "") = 0;

    // ---------- Жизненный цикл ----------
    virtual bool set_status(MemoryId id, const std::string& status) = 0;
    virtual bool set_priority(MemoryId id, const std::string& priority) = 0;
    virtual bool archive(MemoryId id) = 0;
    virtual bool restore(MemoryId id) = 0;

    // ---------- Статистика / конфиг ----------
    virtual Stats stats() const = 0;
    virtual DetailedStats detailed_stats() const = 0;
    virtual bool enabled() const = 0;
    virtual const MemoryConfig& config() const = 0;
    virtual void set_config(const MemoryConfig& cfg) = 0;

    // ---------- Сохранение ----------
    virtual void save() = 0;
    virtual bool compact() = 0;
};

// Фабрика: создать экземпляр памяти по конфигу.
std::unique_ptr<IMemory> make_memory(const MemoryConfig& cfg);

} // namespace SHam::Memory