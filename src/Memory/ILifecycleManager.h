#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MemoryEntry.h"

namespace SHam::Memory {

// Управление жизненным циклом заметок: статус, приоритет, архивация.
class ILifecycleManager {
public:
    virtual ~ILifecycleManager() = default;

    // Установить статус (active/completed/archived).
    virtual bool set_status(MemoryId id, const std::string& status) = 0;

    // Установить приоритет (low/medium/high/critical).
    virtual bool set_priority(MemoryId id, const std::string& priority) = 0;

    // Архивировать заметку.
    virtual bool archive(MemoryId id) = 0;

    // Восстановить из архива.
    virtual bool restore(MemoryId id) = 0;

    // Все id с заданным статусом.
    virtual std::vector<MemoryId> by_status(const std::string& status) const = 0;

    // Все id с приоритетом >= указанного.
    virtual std::vector<MemoryId> by_min_priority(const std::string& min_priority) const = 0;

    // Внутренние helpers (используются фасадом при загрузке/обновлении).
    virtual void track(MemoryId id) = 0;
    virtual void untrack(MemoryId id) = 0;
    virtual void apply_from(const Record& rec) = 0;
};

} // namespace SHam::Memory