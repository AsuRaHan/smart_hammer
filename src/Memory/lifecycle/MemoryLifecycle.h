#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../ILifecycleManager.h"

namespace SHam::Memory {

// Управление статусами и приоритетами заметок в памяти.
// Хранит состояние в памяти; фасад синхронизирует его со схранилищем.
class MemoryLifecycle : public ILifecycleManager {
public:
    bool set_status(MemoryId id, const std::string& status) override;
    bool set_priority(MemoryId id, const std::string& priority) override;
    bool archive(MemoryId id) override;
    bool restore(MemoryId id) override;

    std::vector<MemoryId> by_status(const std::string& status) const override;
    std::vector<MemoryId> by_min_priority(const std::string& min_priority) const override;

    // Применение состояния к записи (после загрузки/обновления).
    void apply_to(Record& rec) const;
    void apply_from(const Record& rec);

    // Все известные id (для обхода).
    void track(MemoryId id);
    void untrack(MemoryId id);
    const std::unordered_set<MemoryId>& all_ids() const { return ids_; }

private:
    static int priority_rank(const std::string& p);

    // id -> статус / приоритет
    std::unordered_map<MemoryId, std::string> status_;
    std::unordered_map<MemoryId, std::string> priority_;
    std::unordered_map<std::string, std::unordered_set<MemoryId>> status_index_;
    std::unordered_set<MemoryId> ids_;
};

} // namespace SHam::Memory