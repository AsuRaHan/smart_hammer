#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "IMemory.h"
#include "MemoryEntry.h"
#include "MemoryConfig.h"  // новый API — берём здесь типы Entry/Config/Stats

namespace SHam::Memory {

// Адаптер: ядро IMemory -> старый интерфейс SHam::LongTermMemory.
// Имеет те же сигнатуры методов, что и LongTermMemory, но делегирует вызовы
// в новую подсистему. Не наследуется от LongTermMemory (её методы не виртуальны).
class LegacyLongTermMemoryAdapter {
public:
    explicit LegacyLongTermMemoryAdapter(std::unique_ptr<IMemory> memory);
    ~LegacyLongTermMemoryAdapter();

    MemoryId remember(const std::string& text,
                      const std::string& category = "");

    bool forget(MemoryId id);
    std::size_t forget_category(const std::string& category);
    void clear();

    std::vector<Entry> recall(const std::string& query,
                              int top_k = 0,
                              const std::string& category = "");
    std::optional<Entry> get_by_id(MemoryId id);

    std::vector<Entry> recall_status(const std::string& query,
                                     int top_k,
                                     const std::string& status_filter = "");
    std::vector<Entry> recall_priority(const std::string& query,
                                       int top_k,
                                       const std::string& min_priority = "low");
    std::vector<Entry> recall_tags(const std::string& query,
                                   int top_k,
                                   const std::vector<std::string>& required_tags);
    std::vector<Entry> recall_referenced(MemoryId id,
                                         int top_k = 0,
                                         const std::string& category = "");
    std::vector<Entry> recall_dependents(MemoryId id,
                                         int top_k = 0,
                                         const std::string& category = "");

    bool forget_with_dependencies(MemoryId id);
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
                const std::string& commit_hash = "");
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

    Stats stats();
    bool enabled();
    DetailedStats detailed_stats();
    const MemoryConfig& config();
    void set_config(const MemoryConfig& cfg);
    void save();
    bool compact();

    IMemory* get() { return memory_.get(); }

private:
    std::unique_ptr<IMemory> memory_;

    static Entry to_legacy_entry(const Memory::Entry& e);
    static MemoryConfig to_legacy_config(const MemoryConfig& cfg);
    static Memory::Entry from_legacy_entry(const Entry& e);
};

} // namespace SHam::Memory