#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "../IMemoryIndex.h"
#include "../MemoryConfig.h"

#include "hnswlib/hnswlib.h"

namespace SHam::Memory {

// Гибридный индекс: HNSW (векторы) + инвертированный индекс по ключевым словам.
// hnswlib требует полного типа в заголовке — поэтому unique_ptr здесь.
class HnswIndex : public IMemoryIndex {
public:
    HnswIndex(std::size_t dim, const HnswConfig& hnsw, const HybridConfig& hybrid);

    void add(MemoryId id, const std::vector<float>& embedding,
             const std::string& text, const std::string& category) override;

    void remove(MemoryId id) override;
    void rebuild() override;

    std::vector<SearchHit> search(const std::vector<float>& query_embedding,
                                  const std::string& query_text,
                                  int top_k,
                                  const std::string& category_filter) const override;

    std::size_t size() const override { return live_ids_.size(); }
    std::size_t dimension() const override { return dim_; }

    // Перезагрузить индекс из записей (вызывается после load / compact).
    void load_records(const std::vector<Record>& records);

private:
    static std::vector<std::string> tokenize(const std::string& s);
    static bool is_stopword(const std::string& t);

    std::size_t dim_;
    HnswConfig hnsw_cfg_;
    HybridConfig hybrid_cfg_;

    std::unique_ptr<hnswlib::SpaceInterface<float>> space_;
    std::unique_ptr<hnswlib::HierarchicalNSW<float>> hnsw_;
    std::size_t hnsw_max_elements_ = 4096;

    // id -> индекс в hnsw (hnswlib использует свои label = size_t)
    std::unordered_map<MemoryId, hnswlib::labeltype> id_to_label_;
    std::unordered_map<hnswlib::labeltype, MemoryId> label_to_id_;

    // keyword -> набор id
    std::unordered_map<std::string, std::unordered_set<MemoryId>> keyword_index_;
    // id -> текст (для ключевого поиска и фильтрации)
    std::unordered_map<MemoryId, std::string> id_to_text_;
    // id -> категория
    std::unordered_map<MemoryId, std::string> id_to_category_;
    // Мёртвые id (помечены на удаление, но ещё в hnsw)
    std::unordered_set<MemoryId> dead_ids_;
    std::unordered_set<MemoryId> live_ids_;

    hnswlib::labeltype next_label_ = 1;
};

} // namespace SHam::Memory