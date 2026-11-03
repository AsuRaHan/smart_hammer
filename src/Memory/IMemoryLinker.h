#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MemoryEntry.h"

namespace SHam::Memory {

// Управление связями между заметками (граф знаний).
class IMemoryLinker {
public:
    virtual ~IMemoryLinker() = default;

    // Создать связь from -> to заданного типа.
    virtual bool link(MemoryId from, MemoryId to, LinkType type) = 0;

    // Удалить связь.
    virtual bool unlink(MemoryId from, MemoryId to, LinkType type) = 0;

    // Заметки, на которые ссылается id (kReference из id).
    virtual std::vector<MemoryId> references(MemoryId id) const = 0;

    // Заметки, от которых зависит id (kDependency из id).
    virtual std::vector<MemoryId> dependencies(MemoryId id) const = 0;

    // Заметки, для которых id требуется (kRequiredBy из id).
    virtual std::vector<MemoryId> required_by(MemoryId id) const = 0;

    // Все связанные заметки (любого типа).
    virtual std::vector<MemoryId> related(MemoryId id) const = 0;

    // Удалить все связи, затрагивающие id (при удалении заметки).
    virtual void clear_links(MemoryId id) = 0;
};

} // namespace SHam::Memory