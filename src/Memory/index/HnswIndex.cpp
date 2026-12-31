#include "HnswIndex.h"

#include "Core/Log.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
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
    : dim_(0), hnsw_cfg_(hnsw), hybrid_cfg_(hybrid) {
    if (dim > 0) {
        // Eager init: сохраняем старое поведение для тестов / известной dim.
        if (!ensure_initialized(dim)) {
            spdlog::error("[HnswIndex] eager init failed for dim={}", dim);
        }
    } else {
        spdlog::info("[HnswIndex] created with dim=0 — lazy init on first embedding");
    }
}

bool HnswIndex::ensure_initialized(std::size_t dim) {
    if (dim == 0) {
        spdlog::warn("[HnswIndex] cannot initialize with dim=0");
        return false;
    }
    if (dim_ == dim) return true;              // уже инициализирован этой dim
    if (dim_ != 0) {
        // Разные размерности в одном индексе — фатально. hnswlib не умеет
        // менять dim на лету. Отклоняем точку, а не портим индекс.
        spdlog::error("[HnswIndex] dimension mismatch: index dim={} vs incoming {}, "
                      "point rejected. This happens if the embedder model changed; "
                      "run clear()/compact() and rebuild the memory to reindex.",
                      dim_, dim);
        return false;
    }
    // Первая инициализация.
    dim_ = dim;
    space_ = std::make_unique<hnswlib::InnerProductSpace>(dim_);
    hnsw_ = std::make_unique<hnswlib::HierarchicalNSW<float>>(
        space_.get(), hnsw_max_elements_, hnsw_cfg_.M, hnsw_cfg_.ef_construction);
    spdlog::info("[HnswIndex] lazily initialized with dim={}", dim_);
    return true;
}

void HnswIndex::reset_locked() {
    dim_ = 0;
    space_.reset();
    hnsw_.reset();
    id_to_label_.clear();
    label_to_id_.clear();
    keyword_index_.clear();
    id_to_text_.clear();
    id_to_category_.clear();
    dead_ids_.clear();
    live_ids_.clear();
    next_label_ = 1;
}

void HnswIndex::add(MemoryId id, const std::vector<float>& embedding,
                    const std::string& text, const std::string& category) {
    if (id == kInvalidMemoryId) return;

    // «add = replace»: сначала вычищаем предыдущее состояние этого id.
    remove(id);

    // (1) Ключевая часть — всегда, независимо от эмбеддинга.
    id_to_text_[id] = text;
    id_to_category_[id] = category;
    live_ids_.insert(id);
    dead_ids_.erase(id);
    for (const auto& tok : tokenize(text)) {
        if (is_stopword(tok)) continue;
        keyword_index_[tok].insert(id);
    }

    // (2) Векторная часть — только если есть валидный эмбеддинг и индекс готов.
    if (!embedding.empty() && hnsw_ != nullptr) {
        if (!ensure_initialized(embedding.size())) {
            // Дим несовпадает или индекс не может быть инициализирован —
            // точка остаётся в keyword_index_, но не добавляется в HNSW.
            spdlog::warn("[HnswIndex::add] ensure_initialized failed for dim={}, id={}", embedding.size(), id);
            return;
        }
    }

    auto label = next_label_++;
    id_to_label_[id] = label;
    label_to_id_[label] = id;

    try {
        hnsw_->addPoint(embedding.data(), label);
        spdlog::debug("[HnswIndex::add] id={} point added (dim={})", id, dim_);
    } catch (const std::exception& e) {
        spdlog::error("[HnswIndex::add] id={} addPoint threw: {}", id, e.what());
        id_to_label_.erase(id);
        label_to_id_.erase(label);
    } catch (...) {
        spdlog::error("[HnswIndex::add] id={} addPoint threw unknown exception", id);
        id_to_label_.erase(id);
        label_to_id_.erase(label);
    }
}

void HnswIndex::remove(MemoryId id) {
    if (id == kInvalidMemoryId) return;
    auto it = id_to_label_.find(id);
    if (it != id_to_label_.end()) {
        // Помечаем точку удалённой в HNSW, чтобы graph сразу исключал её
        // при поиске searchKnn (не дожидаясь перезапуска программы).
        if (hnsw_ != nullptr) {
            try {
                hnsw_->markDelete(it->second);
            } catch (const std::exception& e) {
                SPDLOG_WARN("[HnswIndex::remove] id={} markDelete threw: {}", id, e.what());
            } catch (...) {
                SPDLOG_WARN("[HnswIndex::remove] id={} markDelete threw unknown exception", id);
            }
        }
        // Чистим оба маппинга, чтобы label_to_id_ не тёк на update.
        label_to_id_.erase(it->second);
        id_to_label_.erase(it);
    }
    dead_ids_.insert(id);
    live_ids_.erase(id);
    id_to_text_.erase(id);
    id_to_category_.erase(id);

    for (auto& [tok, ids] : keyword_index_) {
        ids.erase(id);
    }
}

void HnswIndex::rebuild() {
    if (live_ids_.empty()) {
        reset_locked();
        spdlog::debug("[HnswIndex::rebuild] reset to uninitialized (dim=0)");
        return;
    }
    spdlog::debug("[HnswIndex::rebuild] use load_records() instead");
}

void HnswIndex::load_records(const std::vector<Record>& records) {
    reset_locked();
    for (const auto& rec : records) {
        add(rec.id, rec.embedding, rec.text, rec.category);
    }
    spdlog::info("[HnswIndex::load_records] loaded {} records, live={}, dim={}",
                 records.size(), live_ids_.size(), dim_);
}

std::vector<SearchHit> HnswIndex::search(const std::vector<float>& query_embedding,
                                         const std::string& query_text,
                                         int top_k,
                                         const std::string& category_filter) const {
    std::vector<SearchHit> results;
    std::vector<std::pair<hnswlib::labeltype, float>> vec_results;

    SPDLOG_INFO("[HnswIndex::search] query_embedding.size={} dim_={} live_ids={} "
                "category_filter='{}' top_k={}",
                query_embedding.size(), dim_, live_ids_.size(), category_filter, top_k);

    // Векторный поиск — только если индекс инициализирован и dim совпадает.
    if (dim_ != 0
        && !query_embedding.empty()
        && query_embedding.size() == dim_
        && hnsw_ != nullptr
        && !live_ids_.empty()) {
        auto k = std::min<std::size_t>(top_k > 0 ? top_k : 50, live_ids_.size());
        SPDLOG_INFO("[HnswIndex::search] vector search k={}", k);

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
                for (MemoryId id : it->second) keyword_matched.insert(id);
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
        // InnerProductDistance = 1 - dot (для L2-норм = 1 - cosine).
        // Преобразуем в similarity: больше = ближе.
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