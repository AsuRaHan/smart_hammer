#include "HnswIndex.h"

#include "Core/Log.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace SHam::Memory {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

float l2_norm(const std::vector<float>& v) {
    float n = 0.0f;
    for (float x : v) n += x * x;
    return std::sqrt(n);
}

} // namespace

HnswIndex::HnswIndex(std::size_t dim, const HnswConfig& hnsw,
                     const HybridConfig& hybrid)
    : dim_(dim), hnsw_cfg_(hnsw), hybrid_cfg_(hybrid) {
    space_ = std::make_unique<hnswlib::InnerProductSpace>(dim_);
    hnsw_ = std::make_unique<hnswlib::HierarchicalNSW<float>>(
        space_.get(), hnsw_max_elements_, hnsw_cfg_.M, hnsw_cfg_.ef_construction);
}

void HnswIndex::add(MemoryId id, const std::vector<float>& embedding,
                    const std::string& text, const std::string& category) {
    if (id == kInvalidMemoryId) return;
    remove(id);

    auto label = next_label_++;
    id_to_label_[id] = label;
    label_to_id_[label] = id;

    spdlog::info("[HnswIndex::add] id={} dim={} добавляю точку embedding.size={}", id, dim_, embedding.size());
    //if (embedding.empty() || embedding.size() != dim_) {
    //    spdlog::error(
    //        "[HnswIndex::add] id={} пропускаю точку: size={} dim_={}",
    //        id, embedding.size(), dim_);
    //    SPDLOG_WARN("[HnswIndex::add] id={} embedding.size={} dim_={} — embedder вернул пустой/неподходящий вектор",
    //                id, embedding.size(), dim_);
    //    spdlog::warn("[HnswIndex::add] id={} embedding первых 5: {}", id,
    //                 embedding.empty() ? "(empty)" : std::to_string(embedding[0]) + "," + std::to_string(embedding[1]) + "," + std::to_string(embedding[2]) + "," + std::to_string(embedding[3]) + "," + std::to_string(embedding[4]));
    //    return;
    //}
    try {
        hnsw_->addPoint(embedding.data(), label);
        spdlog::debug("[HnswIndex::add] id={} точка добавлена", id);
    } catch (const std::exception& e) {
        spdlog::error(
            "[HnswIndex::add] id={} addPoint выбросил исключение: {}", id, e.what());
        return;
    } catch (...) {
        spdlog::error("[HnswIndex::add] id={} addPoint выбросил неизвестное исключение");
        return;
    }

    id_to_text_[id] = text;
    id_to_category_[id] = category;
    live_ids_.insert(id);
    dead_ids_.erase(id);

    for (const auto& tok : tokenize(text)) {
        if (is_stopword(tok)) continue;
        keyword_index_[tok].insert(id);
    }
}

void HnswIndex::remove(MemoryId id) {
    if (id == kInvalidMemoryId) return;
    auto it = id_to_label_.find(id);
    if (it == id_to_label_.end()) return;

    dead_ids_.insert(id);
    live_ids_.erase(id);
    id_to_text_.erase(id);
    id_to_category_.erase(id);

    for (auto& [tok, ids] : keyword_index_) {
        ids.erase(id);
    }
    id_to_label_.erase(it);
}

void HnswIndex::rebuild() {
    if (live_ids_.empty()) {
        hnsw_ = std::make_unique<hnswlib::HierarchicalNSW<float>>(
            space_.get(), hnsw_max_elements_, hnsw_cfg_.M, hnsw_cfg_.ef_construction);
        next_label_ = 1;
        id_to_label_.clear();
        label_to_id_.clear();
        return;
    }
    spdlog::debug("[HnswIndex] rebuild: use load_records() instead");
}

void HnswIndex::load_records(const std::vector<Record>& records) {
    space_ = std::make_unique<hnswlib::InnerProductSpace>(dim_);
    hnsw_ = std::make_unique<hnswlib::HierarchicalNSW<float>>(
        space_.get(), hnsw_max_elements_, hnsw_cfg_.M, hnsw_cfg_.ef_construction);

    id_to_label_.clear();
    label_to_id_.clear();
    keyword_index_.clear();
    id_to_text_.clear();
    id_to_category_.clear();
    dead_ids_.clear();
    live_ids_.clear();
    next_label_ = 1;

    for (const auto& rec : records) {
        add(rec.id, rec.embedding, rec.text, rec.category);
    }
}

std::vector<SearchHit> HnswIndex::search(const std::vector<float>& query_embedding,
                                          const std::string& query_text,
                                          int top_k,
                                          const std::string& category_filter) const {
    std::vector<SearchHit> results;
    std::vector<std::pair<hnswlib::labeltype, float>> vec_results;
    SPDLOG_INFO("[HnswIndex::search] query_embedding.size={} dim_={} live_ids={} category_filter='{}' top_k={}",
                query_embedding.size(), dim_, live_ids_.size(), category_filter, top_k);
    if (!query_embedding.empty() && query_embedding.size() == dim_ && !live_ids_.empty()) {
        auto k = std::min<std::size_t>(top_k > 0 ? top_k : 50, live_ids_.size());
        SPDLOG_INFO("[HnswIndex::search] выполняется векторный поиск k={}", k);

        std::priority_queue<std::pair<float, hnswlib::labeltype>,
                            std::vector<std::pair<float, hnswlib::labeltype>>,
                            std::less<std::pair<float, hnswlib::labeltype>>> pq =
            hnsw_->searchKnn(query_embedding.data(), k);
        vec_results.reserve(pq.size());
        while (!pq.empty()) {
            auto [dist, label] = pq.top();
            pq.pop();
            vec_results.emplace_back(label, dist);
        }
    }

    std::unordered_set<MemoryId> keyword_matched;
    if (hybrid_cfg_.enabled && !query_text.empty()) {
        for (const auto& tok : tokenize(query_text)) {
            if (is_stopword(tok)) continue;
            auto it = keyword_index_.find(tok);
            if (it != keyword_index_.end()) {
                for (MemoryId id : it->second) {
                    keyword_matched.insert(id);
                }
            }
        }
    }

    std::unordered_map<MemoryId, float> scores;
    for (const auto& [label, dist] : vec_results) {
        auto it = label_to_id_.find(label);
        if (it == label_to_id_.end()) continue;
        MemoryId id = it->second;
        if (dead_ids_.count(id)) continue;
        if (!category_filter.empty() && id_to_category_.at(id) != category_filter) continue;
        // InnerProductDistance = 1 - InnerProduct: меньшее расстояние = более близкий вектор.
        // Преобразуем в similarity (больше = ближе), чтобы сортировка по убыванию отдавала
        // релевантных.
        scores[id] = 1.0f - dist;
    }

    for (MemoryId id : keyword_matched) {
        if (!category_filter.empty() && id_to_category_.at(id) != category_filter) continue;
        if (scores.count(id) == 0) {
            scores[id] = hybrid_cfg_.keyword_weight;
        } else {
            scores[id] += hybrid_cfg_.keyword_weight;
        }
    }

    results.reserve(scores.size());
    for (const auto& [id, score] : scores) {
        results.push_back(SearchHit{id, score});
    }

    std::sort(results.begin(), results.end(),
              [](const SearchHit& a, const SearchHit& b) {
                  return a.score > b.score;
              });

    if (top_k > 0 && (int)results.size() > top_k) {
        results.resize(top_k);
    }

    return results;
}

std::vector<std::string> HnswIndex::tokenize(const std::string& s) {
    std::vector<std::string> tokens;
    std::string cur;
    for (char c : s) {
        if (std::isalnum((unsigned char)c)) {
            cur.push_back((char)std::tolower((unsigned char)c));
        } else if (!cur.empty()) {
            tokens.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) tokens.push_back(cur);
    return tokens;
}

bool HnswIndex::is_stopword(const std::string& t) {
    static const std::unordered_set<std::string> sw = {
        "the", "and", "for", "to", "of", "a", "an", "is", "in", "on", "with",
        "as", "by", "at", "it", "this", "that", "are", "was", "were", "be",
        "or", "from", "into", "than", "their", "then", "there", "which",
        "who", "what", "when", "where", "will", "would", "should", "can",
        "has", "have", "had", "do", "does", "did", "not", "no", "so", "if",
        "в", "на", "и", "с", "по", "за", "от", "из", "для", "не", "что",
        "как", "это", "то", "а", "но", "да", "если", "или"
    };
    return sw.count(t) > 0;
}

} // namespace SHam::Memory
