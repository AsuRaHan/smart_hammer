#include "MemoryFacade.h"

#include "Core/Log.h"

#include <ctime>

namespace SHam::Memory {

namespace {

// === DEBUG: отладочный ввод для поиска deadlock'а в памяти ===
void DBGEnter(const char* who) {
    SPDLOG_TRACE("[DBG:memory] ENTER {}", who);
}
void DBGText(const char* who, const std::string& t) {
    SPDLOG_TRACE("[DBG:memory] {} text len={} | preview='{}'",
                 who, t.size(), t.size() <= 120 ? t : (std::string(t).substr(0, 120) + "..."));
}
void DBGExit(const char* who, const std::string& res) {
    SPDLOG_TRACE("[DBG:memory] EXIT {} res len={} | preview='{}'",
                 who, res.size(), res.size() <= 120 ? res : (std::string(res).substr(0, 120) + "..."));
}
// === Конец DEBUG ===

std::string normalize_category(const std::string& cat) {
    std::string out;
    out.reserve(cat.size());
    for (char c : cat) {
        if (std::isalnum((unsigned char)c) || c == '_' || c == '-') {
            out.push_back((char)std::tolower((unsigned char)c));
        }
    }
    return out.empty() ? std::string{Status::kActive} : out;
}

std::size_t utf8_chars(const std::string& s) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t lead = ((c >> 7) == 0) ? 1
                       : ((c >> 5) == 0x6) ? 2
                       : ((c >> 4) == 0xE) ? 3 : 4;
        n += 1;
        i += lead - 1;
    }
    return n;
}

} // namespace

MemoryFacade::MemoryFacade(MemoryConfig cfg,
                           std::unique_ptr<IMemoryStorage> storage,
                           std::unique_ptr<IMemoryIndex> index,
                           std::unique_ptr<IMemoryLinker> linker,
                           std::unique_ptr<ICategorizer> categorizer,
                           std::unique_ptr<ILifecycleManager> lifecycle,
                           std::unique_ptr<IEmbeddingProvider> embedder)
    : cfg_(std::move(cfg)),
      storage_(std::move(storage)),
      index_(std::move(index)),
      linker_(std::move(linker)),
      categorizer_(std::move(categorizer)),
      lifecycle_(std::move(lifecycle)),
      embedder_(std::move(embedder)) {
    if (!categorizer_) categorizer_ = std::make_unique<AutoCategorizer>(cfg_.default_category);
    if (!lifecycle_) lifecycle_ = std::make_unique<MemoryLifecycle>();
    if (!embedder_) {
        if (cfg_.embedder.mode == EmbedderConfig::Mode::kRemote) {
            embedder_ = std::make_unique<RemoteEmbeddingProvider>(
                cfg_.embedder.base_url, cfg_.embedder.api_key,
                cfg_.embedder.model, cfg_.embedder.timeout_sec);
        } else {
            embedder_ = std::make_unique<NullEmbeddingProvider>();
        }
    }
    spdlog::info("[MemoryFacade] initialized (dir={}, enabled={}, embedder_available={})",
                 cfg_.dir, cfg_.enabled, embedder_->available());
}

MemoryFacade::~MemoryFacade() = default;

bool MemoryFacade::ensure_loaded() const {
    if (!loaded_) {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!loaded_) {
            storage_->load();
            index_->load_records(storage_->all_records());
            for (const auto& rec : storage_->all_records()) {
                lifecycle_->track(rec.id);
                lifecycle_->apply_from(rec);
                for (auto ref : rec.references)
                    linker_->link(rec.id, ref, LinkType::kReference);
                for (auto dep : rec.dependencies)
                    linker_->link(rec.id, dep, LinkType::kDependency);
                for (auto req : rec.required_by)
                    linker_->link(rec.id, req, LinkType::kRequiredBy);
            }
            loaded_ = true;
        }
    }
    return loaded_;
}

MemoryId MemoryFacade::remember(const std::string& text,
                                 const std::string& category) {
    DBGEnter("remember");
    DBGText("remember", text);
    if (!cfg_.enabled) { DBGExit("remember", "disabled"); return kInvalidMemoryId; }
    if (text.empty()) { DBGExit("remember", "empty"); return kInvalidMemoryId; }

    if (utf8_chars(text) > cfg_.max_memory_bytes) {
        spdlog::warn("[MemoryFacade] note too long, rejected");
        DBGExit("remember", "too_long");
        return kInvalidMemoryId;
    }

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    DBGEnter("remember (locked)");
    ensure_loaded();
    DBGExit("remember (locked)", "ok");

    std::string cat = category.empty() ? cfg_.default_category : normalize_category(category);
    if (cat.empty()) cat = cfg_.default_category;

    if (category.empty()) {
        cat = categorizer_->categorize(text);
    }

    auto tags = categorizer_->suggest_tags(text);

    Record rec;
    rec.category = cat;
    rec.text = text;
    rec.tags = tags;
    rec.source = Source::kManual;

    std::vector<float> embedding;
    if (embedder_->available()) {
        embedding = embedder_->embed(text);
    }
    rec.embedding = embedding;

    MemoryId id = storage_->append(rec);
    if (id == 0) return kInvalidMemoryId;

    rec.id = id;
    index_->add(id, embedding, text, cat);
    lifecycle_->track(id);
    lifecycle_->apply_from(rec);

    spdlog::debug("[MemoryFacade] remember id={} category='{}'", id, cat);
    return id;
}

bool MemoryFacade::forget(MemoryId id) {
    DBGEnter("forget");
    if (!cfg_.enabled) { DBGExit("forget", "disabled"); return false; }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    DBGEnter("forget (locked)");
    ensure_loaded();
    DBGExit("forget (locked)", "ok");
    linker_->clear_links(id);
    index_->remove(id);
    lifecycle_->untrack(id);
    auto r = storage_->remove(id);
    DBGExit("forget", "ok");
    return r;
}

std::size_t MemoryFacade::forget_category(const std::string& category) {
    DBGEnter("forget_category");
    if (!cfg_.enabled) { DBGExit("forget_category", "disabled"); return 0; }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    DBGEnter("forget_category (locked)");
    ensure_loaded();
    DBGExit("forget_category (locked)", "ok");

    std::size_t removed = 0;
    auto all = storage_->all_records();
    for (const auto& rec : all) {
        if (rec.category == category) {
            linker_->clear_links(rec.id);
            index_->remove(rec.id);
            lifecycle_->untrack(rec.id);
            storage_->remove(rec.id);
            removed++;
        }
    }
    return removed;
}

void MemoryFacade::clear() {
    DBGEnter("clear");
    if (!cfg_.enabled) { DBGExit("clear", "disabled"); return; }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    DBGEnter("clear (locked)");
    loaded_ = false;
    storage_ = std::make_unique<AppendOnlyStorage>(cfg_.dir);
    index_->rebuild();
    lifecycle_ = std::make_unique<MemoryLifecycle>();
    linker_ = std::make_unique<MemoryLinker>();
    DBGExit("clear", "ok");
}

Entry MemoryFacade::to_entry(const Record& rec) const {
    Entry e;
    e.id = rec.id;
    e.text = rec.text;
    e.category = rec.category;
    e.created_at = static_cast<std::time_t>(rec.created_at);
    e.updated_at = static_cast<std::time_t>(rec.updated_at);
    e.score = 0.0f;
    e.tags = rec.tags;
    e.references = rec.references;
    e.dependencies = rec.dependencies;
    e.required_by = rec.required_by;
    e.status = rec.status;
    e.priority = rec.priority;
    e.source = rec.source;
    e.project = rec.project;
    e.branch = rec.branch;
    e.commit_hash = rec.commit_hash;
    return e;
}

std::vector<Entry> MemoryFacade::hits_to_entries(const std::vector<SearchHit>& hits) const {
    std::vector<Entry> out;
    out.reserve(hits.size());
    for (const auto& h : hits) {
        auto rec_opt = storage_->get(h.id);
        if (!rec_opt) continue;
        Entry e = to_entry(*rec_opt);
        e.score = h.score;
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<Entry> MemoryFacade::recall(const std::string& query,
                                         int top_k,
                                         const std::string& category) const {
    DBGEnter("recall");
    DBGText("recall", query);
    if (!cfg_.enabled) { DBGExit("recall", "disabled"); return {}; }
    if (top_k <= 0) top_k = cfg_.recall_k;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    DBGEnter("recall (locked)");
    ensure_loaded();
    DBGExit("recall (locked)", "ok");

    std::vector<float> query_embedding;
    if (embedder_->available()) {
        query_embedding = embedder_->embed(query);
    }

    auto hits = index_->search(query_embedding, query, top_k, category);
    auto result = hits_to_entries(hits);
    DBGExit("recall", "hits=" + std::to_string(result.size()));
    return result;
}

std::optional<Entry> MemoryFacade::get_by_id(MemoryId id) const {
    if (!cfg_.enabled) return std::nullopt;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    auto rec_opt = storage_->get(id);
    if (!rec_opt) return std::nullopt;
    return to_entry(*rec_opt);
}

std::vector<Entry> MemoryFacade::recall_status(const std::string& query,
                                                int top_k,
                                                const std::string& status_filter) const {
    if (!cfg_.enabled) return {};
    if (top_k <= 0) top_k = cfg_.recall_k;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    std::vector<float> query_embedding;
    if (embedder_->available()) query_embedding = embedder_->embed(query);

    auto hits = index_->search(query_embedding, query, top_k * 4, "");
    std::vector<Entry> out;
    for (const auto& h : hits) {
        auto rec_opt = storage_->get(h.id);
        if (!rec_opt || rec_opt->status != status_filter) continue;
        Entry e = to_entry(*rec_opt);
        e.score = h.score;
        out.push_back(std::move(e));
        if ((int)out.size() >= top_k) break;
    }
    return out;
}

std::vector<Entry> MemoryFacade::recall_priority(const std::string& query,
                                                  int top_k,
                                                  const std::string& min_priority) const {
    if (!cfg_.enabled) return {};
    if (top_k <= 0) top_k = cfg_.recall_k;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    SPDLOG_INFO("[recall_priority] query='{}' top_k={} enabled={} embedder_available={}",
                query, top_k, cfg_.enabled, embedder_->available());

    auto ids = lifecycle_->by_min_priority(min_priority);
    SPDLOG_INFO("[recall_priority] candidates by_min_priority min_priority='{}' count={}",
                min_priority, ids.size());
    std::vector<float> query_embedding;
    if (embedder_->available()) {
        SPDLOG_INFO("[recall_priority] вызываем embedder_->embed(query)");
        query_embedding = embedder_->embed(query);
        SPDLOG_INFO("[recall_priority] embedder вернул вектор size={} из {} dim_",
                    query_embedding.size(), ids.size(), index_->dimension());
    } else {
        SPDLOG_WARN("[recall_priority] embedder НЕ доступен, используем только приоритет");
    }

    auto hits = index_->search(query_embedding, query, top_k * 4, "");
    std::vector<Entry> out;
    for (const auto& h : hits) {
        if (std::find(ids.begin(), ids.end(), h.id) == ids.end()) continue;
        auto rec_opt = storage_->get(h.id);
        if (!rec_opt) continue;
        Entry e = to_entry(*rec_opt);
        e.score = h.score;
        out.push_back(std::move(e));
        if ((int)out.size() >= top_k) break;
    }
    return out;
}

std::vector<Entry> MemoryFacade::recall_tags(const std::string& query,
                                              int top_k,
                                              const std::vector<std::string>& required_tags) const {
    if (!cfg_.enabled) return {};
    if (top_k <= 0) top_k = cfg_.recall_k;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    SPDLOG_INFO("[recall_tags] query='{}' top_k={} required_tags={} embedder_available={}",
                query, top_k, required_tags.size(), embedder_->available());

    std::vector<float> query_embedding;
    if (embedder_->available()) {
        SPDLOG_INFO("[recall_tags] вызываем embedder_->embed(query)");
        query_embedding = embedder_->embed(query);
        SPDLOG_INFO("[recall_tags] embedder вернул вектор size={}", query_embedding.size());
    } else {
        SPDLOG_WARN("[recall_tags] embedder НЕ доступен");
    }

    auto hits = index_->search(query_embedding, query, top_k * 8, "");
    std::vector<Entry> out;
    for (const auto& h : hits) {
        auto rec_opt = storage_->get(h.id);
        if (!rec_opt) continue;
        bool has_all = true;
        for (const auto& tag : required_tags) {
            if (std::find(rec_opt->tags.begin(), rec_opt->tags.end(), tag) == rec_opt->tags.end()) {
                has_all = false;
                break;
            }
        }
        if (!has_all) continue;
        Entry e = to_entry(*rec_opt);
        e.score = h.score;
        out.push_back(std::move(e));
        if ((int)out.size() >= top_k) break;
    }
    return out;
}

std::vector<Entry> MemoryFacade::recall_referenced(MemoryId id,
                                                    int top_k,
                                                    const std::string& category) const {
    if (!cfg_.enabled) return {};
    if (top_k <= 0) top_k = cfg_.recall_k;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    auto refs = linker_->references(id);
    if (!category.empty()) {
        std::erase_if(refs, [&](MemoryId rid) {
            auto rec = storage_->get(rid);
            return !rec || rec->category != category;
        });
    }
    if ((int)refs.size() > top_k) refs.resize(top_k);

    std::vector<Entry> out;
    for (MemoryId rid : refs) {
        auto rec_opt = storage_->get(rid);
        if (!rec_opt) continue;
        out.push_back(to_entry(*rec_opt));
    }
    return out;
}

std::vector<Entry> MemoryFacade::recall_dependents(MemoryId id,
                                                    int top_k,
                                                    const std::string& category) const {
    if (!cfg_.enabled) return {};
    if (top_k <= 0) top_k = cfg_.recall_k;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    auto deps = linker_->dependencies(id);
    if (!category.empty()) {
        std::erase_if(deps, [&](MemoryId did) {
            auto rec = storage_->get(did);
            return !rec || rec->category != category;
        });
    }
    if ((int)deps.size() > top_k) deps.resize(top_k);

    std::vector<Entry> out;
    for (MemoryId did : deps) {
        auto rec_opt = storage_->get(did);
        if (!rec_opt) continue;
        out.push_back(to_entry(*rec_opt));
    }
    return out;
}

bool MemoryFacade::link(MemoryId from, MemoryId to, LinkType type) {
    if (!cfg_.enabled) return false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();
    bool ok = linker_->link(from, to, type);
    if (ok) {
        // Сохраняем связь в storage_: иначе после рестарта она пропадёт.
        auto rec_opt = storage_->get(from);
        if (rec_opt) {
            Record rec = *rec_opt;
            bool added = false;
            switch (type) {
                case LinkType::kReference:
                    if (std::find(rec.references.begin(), rec.references.end(), to) == rec.references.end()) {
                        rec.references.push_back(to);
                        added = true;
                    }
                    break;
                case LinkType::kDependency:
                    if (std::find(rec.dependencies.begin(), rec.dependencies.end(), to) == rec.dependencies.end()) {
                        rec.dependencies.push_back(to);
                        added = true;
                    }
                    break;
                case LinkType::kRequiredBy:
                    if (std::find(rec.required_by.begin(), rec.required_by.end(), to) == rec.required_by.end()) {
                        rec.required_by.push_back(to);
                        added = true;
                    }
                    break;
            }
            if (added) {
                storage_->update(from, rec);
            }
        }
    }
    return ok;
}

bool MemoryFacade::unlink(MemoryId from, MemoryId to, LinkType type) {
    if (!cfg_.enabled) return false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();
    bool ok = linker_->unlink(from, to, type);
    if (ok) {
        // Удаляем связь из storage_: иначе после рестарта она вернётся.
        auto rec_opt = storage_->get(from);
        if (rec_opt) {
            Record rec = *rec_opt;
            bool removed = false;
            // Избегаем объявлений после case-меток (недопустимо в C++).
            std::vector<MemoryId>* target = nullptr;
            switch (type) {
                case LinkType::kReference:  target = &rec.references;  break;
                case LinkType::kDependency: target = &rec.dependencies; break;
                case LinkType::kRequiredBy: target = &rec.required_by;  break;
            }
            if (target) {
                auto it = std::find(target->begin(), target->end(), to);
                if (it != target->end()) {
                    target->erase(it);
                    removed = true;
                }
            }
            if (removed) {
                storage_->update(from, rec);
            }
        }
    }
    return ok;
}

std::vector<Entry> MemoryFacade::related(MemoryId id, int top_k) const {
    if (!cfg_.enabled) return {};
    if (top_k <= 0) top_k = cfg_.recall_k;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    auto rel = linker_->related(id);
    if ((int)rel.size() > top_k) rel.resize(top_k);

    std::vector<Entry> out;
    for (MemoryId rid : rel) {
        auto rec_opt = storage_->get(rid);
        if (!rec_opt) continue;
        out.push_back(to_entry(*rec_opt));
    }
    return out;
}


bool MemoryFacade::update(MemoryId id,
                           const std::string& text,
                           const std::string& category,
                           const std::vector<std::string>& tags,
                           const std::vector<MemoryId>& references,
                           const std::vector<MemoryId>& dependencies,
                           const std::vector<MemoryId>& required_by,
                           const std::string& status,
                           const std::string& priority,
                           const std::string& source,
                           const std::string& project,
                           const std::string& branch,
                           const std::string& commit_hash) {
    if (!cfg_.enabled) return false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();

    auto rec_opt = storage_->get(id);
    if (!rec_opt) return false;
    Record rec = *rec_opt;

    bool changed = false;

    if (!text.empty()) {
        rec.text = text;
        rec.embedding = embedder_->available() ? embedder_->embed(text) : std::vector<float>{};
        changed = true;
    }
    if (!category.empty()) {
        rec.category = normalize_category(category);
        changed = true;
    }
    if (!tags.empty()) { rec.tags = tags; changed = true; }
    if (!references.empty()) { rec.references = references; changed = true; }
    if (!dependencies.empty()) { rec.dependencies = dependencies; changed = true; }
    if (!required_by.empty()) { rec.required_by = required_by; changed = true; }
    if (!status.empty()) { rec.status = status; changed = true; }
    if (!priority.empty()) { rec.priority = priority; changed = true; }
    if (!source.empty()) { rec.source = source; changed = true; }
    if (!project.empty()) { rec.project = project; changed = true; }
    if (!branch.empty()) { rec.branch = branch; changed = true; }
    if (!commit_hash.empty()) { rec.commit_hash = commit_hash; changed = true; }

    if (!changed) return true;

    rec.updated_at = static_cast<std::int64_t>(std::time(nullptr));

    linker_->clear_links(id);
    for (auto ref : rec.references) linker_->link(id, ref, LinkType::kReference);
    for (auto dep : rec.dependencies) linker_->link(id, dep, LinkType::kDependency);
    for (auto req : rec.required_by) linker_->link(id, req, LinkType::kRequiredBy);

    index_->add(id, rec.embedding, rec.text, rec.category);
    lifecycle_->apply_from(rec);

    return storage_->update(id, rec);
}

bool MemoryFacade::update_metadata(MemoryId id,
                                    const std::vector<std::string>& tags,
                                    const std::vector<MemoryId>& references,
                                    const std::vector<MemoryId>& dependencies,
                                    const std::vector<MemoryId>& required_by,
                                    const std::string& status,
                                    const std::string& priority,
                                    const std::string& source,
                                    const std::string& project,
                                    const std::string& branch,
                                    const std::string& commit_hash) {
    return update(id, "", "", tags, references, dependencies, required_by,
                  status, priority, source, project, branch, commit_hash);
}



bool MemoryFacade::set_status(MemoryId id, const std::string& status) {
    if (!cfg_.enabled) return false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();
    if (!lifecycle_->set_status(id, status)) return false;
    auto rec_opt = storage_->get(id);
    if (!rec_opt) return true;
    Record rec = *rec_opt;
    rec.status = status;
    rec.updated_at = static_cast<std::int64_t>(std::time(nullptr));
    return storage_->update(id, rec);
}

bool MemoryFacade::set_priority(MemoryId id, const std::string& priority) {
    if (!cfg_.enabled) return false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();
    if (!lifecycle_->set_priority(id, priority)) return false;
    auto rec_opt = storage_->get(id);
    if (!rec_opt) return true;
    Record rec = *rec_opt;
    rec.priority = priority;
    rec.updated_at = static_cast<std::int64_t>(std::time(nullptr));
    return storage_->update(id, rec);
}

bool MemoryFacade::archive(MemoryId id) {
    return set_status(id, Status::kArchived);
}

bool MemoryFacade::restore(MemoryId id) {
    return set_status(id, Status::kActive);
}

Stats MemoryFacade::stats() const {
    if (!cfg_.enabled) return {};
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();
    Stats s;
    auto all = storage_->all_records();
    s.memory_count = all.size();
    s.physical_records = storage_->physical_record_count();
    for (const auto& r : all) s.byte_count += r.text.size();
    std::unordered_set<std::string> cats;
    for (const auto& r : all) cats.insert(r.category);
    s.category_count = cats.size();
    return s;
}

DetailedStats MemoryFacade::detailed_stats() const {
    if (!cfg_.enabled) return {};
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();
    DetailedStats s;
    auto all = storage_->all_records();
    s.total_count = all.size();
    s.total_byte_count = 0;
    for (const auto& r : all) {
        s.total_byte_count += r.text.size();
        if (r.status == Status::kActive) s.active_count++;
        else if (r.status == Status::kCompleted) s.completed_count++;
        else if (r.status == Status::kArchived) s.archived_count++;
        s.category_count[r.category]++;
        s.priority_count[r.priority]++;
        s.source_count[r.source]++;
    }
    return s;
}

bool MemoryFacade::enabled() const { return cfg_.enabled; }

const MemoryConfig& MemoryFacade::config() const { return cfg_; }

void MemoryFacade::set_config(const MemoryConfig& cfg) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    cfg_ = cfg;
}

void MemoryFacade::save() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!loaded_) return;
    storage_->save();
}

bool MemoryFacade::compact() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    ensure_loaded();
    return storage_->compact();
}


std::unique_ptr<IMemory> make_memory(const MemoryConfig& cfg) {
    auto storage = std::make_unique<AppendOnlyStorage>(cfg.dir);

    // Один экземпляр провайдера: используется и для probe, и в фасаде.
    std::unique_ptr<IEmbeddingProvider> embedder;
    if (cfg.embedder.mode == EmbedderConfig::Mode::kRemote) {
        embedder = std::make_unique<RemoteEmbeddingProvider>(
            cfg.embedder.base_url, cfg.embedder.api_key,
            cfg.embedder.model, cfg.embedder.timeout_sec);
    } else {
        embedder = std::make_unique<NullEmbeddingProvider>();
    }

    // Probe — best-effort. Успех → eager init индекса; неудача → dim=0,
    // индекс лениво инициализируется по первому реальному embed().
    std::size_t dim = 0;
    if (embedder->available()) {
        try {
            auto probe = embedder->embed("dimension_probe");
            if (!probe.empty()) {
                dim = probe.size();
                spdlog::info("[MemoryFacade] dimension probe OK: dim={}", dim);
            } else {
                spdlog::warn("[MemoryFacade] dimension probe empty — "
                             "index will lazy-init on first successful embed");
            }
        } catch (const std::exception& e) {
            spdlog::warn("[MemoryFacade] dimension probe failed: {} — "
                         "index will lazy-init on first successful embed", e.what());
        }
    } else {
        spdlog::info("[MemoryFacade] embedder unavailable at startup — "
                     "index will lazy-init on first successful embed");
    }

    auto index = std::make_unique<HnswIndex>(dim, cfg.hnsw, cfg.hybrid);
    auto linker = std::make_unique<MemoryLinker>();
    auto categorizer = std::make_unique<AutoCategorizer>(cfg.default_category);
    auto lifecycle = std::make_unique<MemoryLifecycle>();

    // Тот же embedder идёт в фасад — probe и facade делят один инстанс.
    return std::make_unique<MemoryFacade>(
        cfg, std::move(storage), std::move(index), std::move(linker),
        std::move(categorizer), std::move(lifecycle), std::move(embedder));
}

} // namespace SHam::Memory
