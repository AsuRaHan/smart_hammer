#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../IMemoryLinker.h"

namespace SHam::Memory {

// In-memory граф связей между заметками.
// Хранит adjacency списки для каждого типа связи.
class MemoryLinker : public IMemoryLinker {
public:
    bool link(MemoryId from, MemoryId to, LinkType type) override;
    bool unlink(MemoryId from, MemoryId to, LinkType type) override;

    std::vector<MemoryId> references(MemoryId id) const override;
    std::vector<MemoryId> dependencies(MemoryId id) const override;
    std::vector<MemoryId> required_by(MemoryId id) const override;
    std::vector<MemoryId> related(MemoryId id) const override;

    void clear_links(MemoryId id) override;

    // Экспорт/импорт связей (для сохранения в хранилище).
    using LinkMap = std::unordered_map<MemoryId, std::vector<std::pair<MemoryId, LinkType>>>;
    LinkMap export_links() const;
    void import_links(const LinkMap& links);

private:
    // from -> [(to, type)]
    std::unordered_map<MemoryId, std::vector<std::pair<MemoryId, LinkType>>> out_;
    // to -> [(from, type)] (обратные связи для быстрого обзора)
    std::unordered_map<MemoryId, std::vector<std::pair<MemoryId, LinkType>>> in_;
};

} // namespace SHam::Memory