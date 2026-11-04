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

class HnswIndex : public IMemoryIndex {
public:
    // dim == 0 → ленивая инициализация по первому непустому эмбеддингу.
    // dim >  0 → немедленная инициализация (для тестов / известной размерности).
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

    void load_records(const std::vector<Record>& records) override;

private:
    static std::vector<std::string> tokenize(const std::string& s);
    static bool is_stopword(const std::string& t);

    // Инициализирует HNSW под dim (первый вызов), либо проверяет совместимость.
    // Возвращает false при несовпадении размерности — точку в HNSW не добавляем.
    bool ensure_initialized(std::size_t dim);

    // Полный сброс в «неинициализированное» состояние.
    void reset_locked();

    std::size_t dim_ = 0;   // 0 = ещё не инициализирован
    HnswConfig hnsw_cfg_;
    HybridConfig hybrid_cfg_;

    std::unique_ptr<hnswlib::SpaceInterface<float>> space_;
    std::unique_ptr<hnswlib::HierarchicalNSW<float>> hnsw_;
    std::size_t hnsw_max_elements_ = 4096;

    std::unordered_map<MemoryId, hnswlib::labeltype> id_to_label_;
    std::unordered_map<hnswlib::labeltype, MemoryId> label_to_id_;

    std::unordered_map<std::string, std::unordered_set<MemoryId>> keyword_index_;
    std::unordered_map<MemoryId, std::string> id_to_text_;
    std::unordered_map<MemoryId, std::string> id_to_category_;
    std::unordered_set<MemoryId> dead_ids_;
    std::unordered_set<MemoryId> live_ids_;

    hnswlib::labeltype next_label_ = 1;
};

} // namespace SHam::Memory