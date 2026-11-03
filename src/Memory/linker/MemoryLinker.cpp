#include "MemoryLinker.h"

#include <algorithm>

namespace SHam::Memory {

namespace {

bool has_link(const std::vector<std::pair<MemoryId, LinkType>>& vec,
              MemoryId to, LinkType type) {
    return std::any_of(vec.begin(), vec.end(),
                       [&](const auto& p) { return p.first == to && p.second == type; });
}

} // namespace

bool MemoryLinker::link(MemoryId from, MemoryId to, LinkType type) {
    if (from == to || from == kInvalidMemoryId || to == kInvalidMemoryId) {
        return false;
    }
    auto& vec = out_[from];
    if (has_link(vec, to, type)) return false;
    vec.emplace_back(to, type);
    in_[to].emplace_back(from, type);
    return true;
}

bool MemoryLinker::unlink(MemoryId from, MemoryId to, LinkType type) {
    auto it = out_.find(from);
    if (it == out_.end()) return false;
    auto& vec = it->second;
    auto new_end = std::remove_if(vec.begin(), vec.end(),
        [&](const auto& p) { return p.first == to && p.second == type; });
    bool removed = (new_end != vec.end());
    vec.erase(new_end, vec.end());
    if (vec.empty()) out_.erase(it);

    // Удаляем обратную связь
    auto it2 = in_.find(to);
    if (it2 != in_.end()) {
        auto& vec2 = it2->second;
        auto new_end2 = std::remove_if(vec2.begin(), vec2.end(),
            [&](const auto& p) { return p.first == from && p.second == type; });
        if (new_end2 != vec2.end()) {
            vec2.erase(new_end2, vec2.end());
            if (vec2.empty()) in_.erase(it2);
        }
    }
    return removed;
}

std::vector<MemoryId> MemoryLinker::references(MemoryId id) const {
    std::vector<MemoryId> result;
    auto it = out_.find(id);
    if (it == out_.end()) return result;
    for (const auto& p : it->second) {
        if (p.second == LinkType::kReference) result.push_back(p.first);
    }
    return result;
}

std::vector<MemoryId> MemoryLinker::dependencies(MemoryId id) const {
    std::vector<MemoryId> result;
    auto it = out_.find(id);
    if (it == out_.end()) return result;
    for (const auto& p : it->second) {
        if (p.second == LinkType::kDependency) result.push_back(p.first);
    }
    return result;
}

std::vector<MemoryId> MemoryLinker::required_by(MemoryId id) const {
    std::vector<MemoryId> result;
    // required_by: кто ссылается на id как kRequiredBy
    auto it = out_.find(id);
    if (it == out_.end()) return result;
    for (const auto& p : it->second) {
        if (p.second == LinkType::kRequiredBy) result.push_back(p.first);
    }
    return result;
}

std::vector<MemoryId> MemoryLinker::related(MemoryId id) const {
    std::vector<MemoryId> result;
    std::unordered_set<MemoryId> seen;
    auto add = [&](MemoryId v) {
        if (v != kInvalidMemoryId && seen.insert(v).second) {
            result.push_back(v);
        }
    };

    auto it = out_.find(id);
    if (it != out_.end()) {
        for (const auto& p : it->second) add(p.first);
    }
    auto it2 = in_.find(id);
    if (it2 != in_.end()) {
        for (const auto& p : it2->second) add(p.first);
    }
    seen.erase(kInvalidMemoryId);
    return result;
}

void MemoryLinker::clear_links(MemoryId id) {
    // Удаляем исходящие
    out_.erase(id);
    // Удаляем входящие
    for (auto& [key, vec] : in_) {
        auto new_end = std::remove_if(vec.begin(), vec.end(),
            [id](const auto& p) { return p.first == id; });
        if (new_end != vec.end()) {
            vec.erase(new_end, vec.end());
            if (vec.empty()) {
                // note: can't erase while iterating easily, collect keys
            }
        }
    }
    // Чистим пустые
    for (auto it = in_.begin(); it != in_.end(); ) {
        if (it->second.empty()) it = in_.erase(it);
        else ++it;
    }
}

MemoryLinker::LinkMap MemoryLinker::export_links() const {
    return out_;
}

void MemoryLinker::import_links(const LinkMap& links) {
    out_ = links;
    in_.clear();
    for (const auto& [from, vec] : links) {
        for (const auto& [to, type] : vec) {
            in_[to].emplace_back(from, type);
        }
    }
}

} // namespace SHam::Memory