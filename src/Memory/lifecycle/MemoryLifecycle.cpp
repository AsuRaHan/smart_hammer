#include "MemoryLifecycle.h"

#include <algorithm>

namespace SHam::Memory {

bool MemoryLifecycle::set_status(MemoryId id, const std::string& status) {
    if (id == kInvalidMemoryId) return false;
    auto prev_it = status_.find(id);
    if (prev_it != status_.end()) {
        status_index_[prev_it->second].erase(id);
    }
    status_[id] = status;
    status_index_[status].insert(id);
    return true;
}

bool MemoryLifecycle::set_priority(MemoryId id, const std::string& priority) {
    if (id == kInvalidMemoryId) return false;
    priority_[id] = priority;
    return true;
}

bool MemoryLifecycle::archive(MemoryId id) {
    return set_status(id, Status::kArchived);
}

bool MemoryLifecycle::restore(MemoryId id) {
    return set_status(id, Status::kActive);
}

std::vector<MemoryId> MemoryLifecycle::by_status(const std::string& status) const {
    auto it = status_index_.find(status);
    if (it == status_index_.end()) return {};
    return std::vector<MemoryId>(it->second.begin(), it->second.end());
}

std::vector<MemoryId> MemoryLifecycle::by_min_priority(const std::string& min_priority) const {
    int min_rank = priority_rank(min_priority);
    std::vector<MemoryId> result;
    for (const auto& [id, p] : priority_) {
        if (priority_rank(p) >= min_rank) result.push_back(id);
    }
    return result;
}

void MemoryLifecycle::apply_to(Record& rec) const {
    auto it = status_.find(rec.id);
    if (it != status_.end()) rec.status = it->second;
    auto it2 = priority_.find(rec.id);
    if (it2 != priority_.end()) rec.priority = it2->second;
}

void MemoryLifecycle::apply_from(const Record& rec) {
    if (rec.id == kInvalidMemoryId) return;
    status_[rec.id] = rec.status;
    priority_[rec.id] = rec.priority;
    status_index_[rec.status].insert(rec.id);
}

void MemoryLifecycle::track(MemoryId id) { ids_.insert(id); }
void MemoryLifecycle::untrack(MemoryId id) { ids_.erase(id); }

int MemoryLifecycle::priority_rank(const std::string& p) {
    if (p == Priority::kCritical) return 4;
    if (p == Priority::kHigh) return 3;
    if (p == Priority::kMedium) return 2;
    return 1; // low и всё остальное
}

} // namespace SHam::Memory