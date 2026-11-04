#include "LegacyAdapter.h"

#include "Core/Log.h"

namespace SHam::Memory {

LegacyLongTermMemoryAdapter::LegacyLongTermMemoryAdapter(
    std::unique_ptr<IMemory> memory)
    : memory_(std::move(memory)) {}

LegacyLongTermMemoryAdapter::~LegacyLongTermMemoryAdapter() = default;

Memory::Entry LegacyLongTermMemoryAdapter::to_legacy_entry(
    const Memory::Entry& e) {
    Memory::Entry le;
    le.id = e.id;
    le.text = e.text;
    le.category = e.category;
    le.created_at = e.created_at;
    le.score = e.score;
    le.tags = e.tags;
    le.references = e.references;
    le.dependencies = e.dependencies;
    le.required_by = e.required_by;
    le.status = e.status;
    le.priority = e.priority;
    le.source = e.source;
    le.project = e.project;
    le.branch = e.branch;
    le.commit_hash = e.commit_hash;
    return le;
}

Memory::Entry LegacyLongTermMemoryAdapter::from_legacy_entry(
    const Entry& e) {
    Memory::Entry ne;
    ne.id = e.id;
    ne.text = e.text;
    ne.category = e.category;
    ne.created_at = e.created_at;
    ne.score = e.score;
    ne.tags = e.tags;
    ne.references = e.references;
    ne.dependencies = e.dependencies;
    ne.required_by = e.required_by;
    ne.status = e.status;
    ne.priority = e.priority;
    ne.source = e.source;
    ne.project = e.project;
    ne.branch = e.branch;
    ne.commit_hash = e.commit_hash;
    return ne;
}

MemoryConfig LegacyLongTermMemoryAdapter::to_legacy_config(
    const MemoryConfig& cfg) {
    MemoryConfig lc;
    lc.dir = cfg.dir;
    lc.enabled = cfg.enabled;
    lc.embedder.mode =
        cfg.embedder.mode == EmbedderConfig::Mode::kRemote
            ? EmbedderConfig::Mode::kRemote
            : EmbedderConfig::Mode::kNone;
    lc.embedder.base_url = cfg.embedder.base_url;
    lc.embedder.api_key = cfg.embedder.api_key;
    lc.embedder.model = cfg.embedder.model;
    lc.embedder.timeout_sec = cfg.embedder.timeout_sec;
    lc.hnsw.M = cfg.hnsw.M;
    lc.hnsw.ef_construction = cfg.hnsw.ef_construction;
    lc.hnsw.ef_search = cfg.hnsw.ef_search;
    lc.hybrid.enabled = cfg.hybrid.enabled;
    lc.hybrid.keyword_weight = cfg.hybrid.keyword_weight;
    lc.max_memory_bytes = cfg.max_memory_bytes;
    lc.default_category = cfg.default_category;
    lc.recall_k = cfg.recall_k;
    lc.compaction.min_records = cfg.compaction.min_records;
    lc.compaction.ratio = cfg.compaction.ratio;
    return lc;
}

MemoryId LegacyLongTermMemoryAdapter::remember(const std::string& text,
                                                const std::string& category) {
    return memory_->remember(text, category);
}

bool LegacyLongTermMemoryAdapter::forget(MemoryId id) {
    return memory_->forget(id);
}

std::size_t LegacyLongTermMemoryAdapter::forget_category(
    const std::string& category) {
    return memory_->forget_category(category);
}

void LegacyLongTermMemoryAdapter::clear() {
    memory_->clear();
}


std::vector<Memory::Entry> LegacyLongTermMemoryAdapter::recall(const std::string& query,
                                                        int top_k,
                                                        const std::string& category) {
    auto entries = memory_->recall(query, top_k, category);
    std::vector<Memory::Entry> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(to_legacy_entry(e));
    return out;
}

std::optional<Memory::Entry> LegacyLongTermMemoryAdapter::get_by_id(MemoryId id) {
    auto opt = memory_->get_by_id(id);
    if (!opt) return std::nullopt;
    return to_legacy_entry(*opt);
}

std::vector<Memory::Entry> LegacyLongTermMemoryAdapter::recall_status(
    const std::string& query, int top_k, const std::string& status_filter) {
    auto entries = memory_->recall_status(query, top_k, status_filter);
    std::vector<Memory::Entry> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(to_legacy_entry(e));
    return out;
}

std::vector<Memory::Entry> LegacyLongTermMemoryAdapter::recall_priority(
    const std::string& query, int top_k, const std::string& min_priority) {
    auto entries = memory_->recall_priority(query, top_k, min_priority);
    std::vector<Memory::Entry> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(to_legacy_entry(e));
    return out;
}

std::vector<Memory::Entry> LegacyLongTermMemoryAdapter::recall_tags(
    const std::string& query, int top_k,
    const std::vector<std::string>& required_tags) {
    auto entries = memory_->recall_tags(query, top_k, required_tags);
    std::vector<Memory::Entry> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(to_legacy_entry(e));
    return out;
}

std::vector<Memory::Entry> LegacyLongTermMemoryAdapter::recall_referenced(
    MemoryId id, int top_k, const std::string& category) {
    auto entries = memory_->recall_referenced(id, top_k, category);
    std::vector<Memory::Entry> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(to_legacy_entry(e));
    return out;
}

std::vector<Memory::Entry> LegacyLongTermMemoryAdapter::recall_dependents(
    MemoryId id, int top_k, const std::string& category) {
    auto entries = memory_->recall_dependents(id, top_k, category);
    std::vector<Memory::Entry> out;
    out.reserve(entries.size());
    for (const auto& e : entries) out.push_back(to_legacy_entry(e));
    return out;
}


bool LegacyLongTermMemoryAdapter::forget_with_dependencies(MemoryId id) {
    auto related = memory_->related(id);
    for (const auto& e : related) {
        memory_->forget(e.id);
    }
    return memory_->forget(id);
}

bool LegacyLongTermMemoryAdapter::update(
    MemoryId id, const std::string& text, const std::string& category,
    const std::vector<std::string>& tags,
    const std::vector<MemoryId>& references,
    const std::vector<MemoryId>& dependencies,
    const std::vector<MemoryId>& required_by,
    const std::string& status, const std::string& priority,
    const std::string& source, const std::string& project,
    const std::string& branch, const std::string& commit_hash) {
    return memory_->update(id, text, category, tags, references, dependencies,
                           required_by, status, priority, source, project,
                           branch, commit_hash);
}

bool LegacyLongTermMemoryAdapter::update_metadata(
    MemoryId id, const std::vector<std::string>& tags,
    const std::vector<MemoryId>& references,
    const std::vector<MemoryId>& dependencies,
    const std::vector<MemoryId>& required_by,
    const std::string& status, const std::string& priority,
    const std::string& source, const std::string& project,
    const std::string& branch, const std::string& commit_hash) {
    return memory_->update_metadata(id, tags, references, dependencies,
                                    required_by, status, priority, source,
                                    project, branch, commit_hash);
}

Memory::Stats LegacyLongTermMemoryAdapter::stats() {
    auto s = memory_->stats();
    Memory::Stats out;
    out.memory_count = s.memory_count;
    out.physical_records = s.physical_records;
    out.byte_count = s.byte_count;
    out.category_count = s.category_count;
    return out;
}

bool LegacyLongTermMemoryAdapter::enabled() { return memory_->enabled(); }

Memory::DetailedStats LegacyLongTermMemoryAdapter::detailed_stats() {
    auto s = memory_->detailed_stats();
    Memory::DetailedStats out;
    out.total_count = s.total_count;
    out.active_count = s.active_count;
    out.completed_count = s.completed_count;
    out.archived_count = s.archived_count;
    out.category_count = s.category_count;
    out.priority_count = s.priority_count;
    out.source_count = s.source_count;
    out.total_byte_count = s.total_byte_count;
    return out;
}

const MemoryConfig& LegacyLongTermMemoryAdapter::config() {
    static MemoryConfig legacy_cfg = to_legacy_config(memory_->config());
    return legacy_cfg;
}

void LegacyLongTermMemoryAdapter::set_config(const MemoryConfig& cfg) {
    MemoryConfig mc;
    mc.dir = cfg.dir;
    mc.enabled = cfg.enabled;
    mc.embedder.mode =
        cfg.embedder.mode == EmbedderConfig::Mode::kRemote
            ? EmbedderConfig::Mode::kRemote
            : EmbedderConfig::Mode::kNone;
    mc.embedder.base_url = cfg.embedder.base_url;
    mc.embedder.api_key = cfg.embedder.api_key;
    mc.embedder.model = cfg.embedder.model;
    mc.embedder.timeout_sec = cfg.embedder.timeout_sec;
    mc.hnsw.M = cfg.hnsw.M;
    mc.hnsw.ef_construction = cfg.hnsw.ef_construction;
    mc.hnsw.ef_search = cfg.hnsw.ef_search;
    mc.hybrid.enabled = cfg.hybrid.enabled;
    mc.hybrid.keyword_weight = cfg.hybrid.keyword_weight;
    mc.max_memory_bytes = cfg.max_memory_bytes;
    mc.default_category = cfg.default_category;
    mc.recall_k = cfg.recall_k;
    mc.compaction.min_records = cfg.compaction.min_records;
    mc.compaction.ratio = cfg.compaction.ratio;
    memory_->set_config(mc);
}

void LegacyLongTermMemoryAdapter::save() { memory_->save(); }

bool LegacyLongTermMemoryAdapter::compact() { return memory_->compact(); }

} // namespace SHam::Memory
