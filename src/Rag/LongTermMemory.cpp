#include "Rag/LongTermMemory.h"

#include "Core/Log.h"
#include "Core/Platform.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>
#include <optional>

namespace SHam {

namespace {

constexpr std::uint32_t kRecordMagic = 0x4C544D31u;   // 'LTM1'
constexpr std::size_t   kEmbedCacheMax = 1024;
constexpr std::size_t   kMaxResponseBytes = 512;      // в remote_embed
constexpr std::size_t   kMaxRecSize = 64u * 1024u * 1024u; // sanity при чтении

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    std::size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Число код-единиц (code points) в UTF-8 строке. body.size() считает байты,
// поэтому для кириллицы в 2 раза меньше — используем это для проверки лимита.
std::size_t body_chars(const std::string& s) {
    std::size_t n = 0;
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t lead = ((c >> 7) == 0) ? 1
                       : ((c >> 5) == 0x6) ? 2
                       : ((c >> 4) == 0xE) ? 3
                       : 4;
        n += 1;
        i += lead;
    }
    return n;
}

// Split "scheme://host:port/path" → ("scheme://host:port", "/path").
void split_url(const std::string& url, std::string& base, std::string& path) {
    base = url;
    path = "/";
    auto scheme = url.find("://");
    std::size_t from = (scheme == std::string::npos) ? 0 : scheme + 3;
    auto slash = url.find('/', from);
    if (slash != std::string::npos) {
        base = url.substr(0, slash);
        path = url.substr(slash);
    }
}

// Заменяет target на tmp. На Windows rename может падать, если target существует.
bool atomic_replace(const std::filesystem::path& tmp,
                    const std::filesystem::path& target) {
    std::error_code ec;
    std::filesystem::rename(tmp, target, ec);
    if (!ec) return true;

    ec.clear();
    std::filesystem::remove(target, ec);
    ec.clear();
    std::filesystem::rename(tmp, target, ec);
    return !ec;
}

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

LongTermMemory::LongTermMemory()
    : LongTermMemory(Config{}) {}

LongTermMemory::LongTermMemory(const Config& cfg)
    : cfg_(cfg) {
    load();
}

LongTermMemory::~LongTermMemory() = default;

// ---------------------------------------------------------------------------
// Small static helpers
// ---------------------------------------------------------------------------

std::vector<float> LongTermMemory::l2_normalize(std::vector<float> v) {
    float n = 0.0f;
    for (float x : v) n += x * x;
    n = std::sqrt(n);
    if (n > 0.0f) for (float& x : v) x /= n;
    return v;
}

std::string LongTermMemory::normalize_category(const std::string& cat) {
    std::string s = cat.empty() ? "general" : cat;
    for (char& c : s) {
        unsigned char u = (unsigned char)c;
        if (!std::isalnum(u) && c != '_' && c != '-') c = '_';
    }
    if (s.empty()) s = "general";
    return s;
}

std::vector<std::string> LongTermMemory::tokenize(const std::string& text) {
    std::vector<std::string> tokens;
    std::string cur;
    for (char c : text) {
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

bool LongTermMemory::is_stopword(const std::string& t) {
    static const std::unordered_set<std::string> sw = {
        "the", "and", "for", "to", "of", "a", "an", "is", "in", "on", "with",
        "as", "by", "at", "it", "this", "that", "are", "was", "were", "be",
        "or", "from", "into", "than", "their", "then", "there", "which",
        "who", "what", "when", "where", "will", "would", "should", "can",
        "has", "have", "had", "do", "does", "did", "not", "no", "so", "if"
    };
    return sw.count(t) > 0;
}

std::uint32_t LongTermMemory::hash_string(const std::string& s) {
    std::uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

const LongTermMemory::Config& LongTermMemory::config() const {
    return cfg_;
}

void LongTermMemory::set_config(const Config& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_ = cfg;
}

bool LongTermMemory::enabled() const {
    return cfg_.enabled;
}

// ---------------------------------------------------------------------------
// Embedding
// ---------------------------------------------------------------------------

std::vector<float> LongTermMemory::embed_text(const std::string& text) const {
    if (cfg_.embedder.mode != EmbedderMode::kRemote) {
        // Детерминированный фолбэк: 384-мерный one-hot по хешу.
        std::vector<float> v(384, 0.0f);
        std::uint32_t h = hash_string(text);
        v[h % 384] = 1.0f;
        return v;
    }

    const std::uint32_t key = hash_string(text);

    // embed_text() вызывается ИЗМЕСТИТЕЛЬНО из remember()/recall(), которые уже
    // держат mutex_. Повторный std::lock_guard того же mutex_ = deadlock
    // ("resource deadlock would occur"). Поэтому здесь std::adopt_lock: lock
    // критической области берётся уже существующим вызывающим методом, а release()
    // отделяет короткие секции (до/после сетевого запроса) друг от друга.
    std::unique_lock<std::mutex> lock(mutex_, std::adopt_lock);
    auto it = embed_cache_.find(key);
    if (it != embed_cache_.end()) return it->second;
    lock.release();

    std::vector<float> result = remote_embed(text);

    std::unique_lock<std::mutex> lock2(mutex_, std::adopt_lock);
    if (embed_cache_.size() >= kEmbedCacheMax) {
        embed_cache_.erase(embed_cache_.begin());
    }
    embed_cache_[key] = result;
    lock2.release();

    return result;
}

std::vector<float> LongTermMemory::remote_embed(const std::string& text) const {
    std::string input = text;
    if (input.size() > kMaxResponseBytes) input = input.substr(0, kMaxResponseBytes);

    nlohmann::json req;
    req["model"] = cfg_.embedder.model;
    req["input"] = input;

    std::string base, path;
    split_url(cfg_.embedder.base_url, base, path);

    httplib::Client cli(base);
    cli.set_read_timeout(cfg_.embedder.timeout_sec, 0);
    cli.set_write_timeout(cfg_.embedder.timeout_sec, 0);
    cli.set_connection_timeout(cfg_.embedder.timeout_sec, 0);

    httplib::Headers headers;
    headers.emplace("Content-Type", "application/json");
    if (!cfg_.embedder.api_key.empty()) {
        headers.emplace("Authorization", "Bearer " + cfg_.embedder.api_key);
    }

    auto res = cli.Post(path.c_str(), headers, req.dump(), "application/json");
    if (!res || res->status != 200) {
        spdlog::warn("[LTM] embed HTTP failed ({}): {}",
                     res ? res->status : -1,
                     res ? "" : httplib::to_string(res.error()));
        return {};
    }

    try {
        auto j = nlohmann::json::parse(res->body);
        std::vector<float> out;

        if (j.contains("embeddings") && j["embeddings"].is_array() &&
            !j["embeddings"].empty() && j["embeddings"][0].is_array()) {
            for (const auto& v : j["embeddings"][0]) out.push_back(v.get<float>());
            return out;
        }
        if (j.contains("embedding") && j["embedding"].is_array()) {
            for (const auto& v : j["embedding"]) out.push_back(v.get<float>());
            return out;
        }
        if (j.contains("data") && j["data"].is_array() && !j["data"].empty()) {
            const auto& first = j["data"][0];
            if (first.contains("embedding") && first["embedding"].is_array()) {
                for (const auto& v : first["embedding"]) out.push_back(v.get<float>());
            }
        }
        return out;
    } catch (const std::exception& ex) {
        spdlog::warn("[LTM] embed response parse error: {}", ex.what());
        return {};
    }
}

// ---------------------------------------------------------------------------
// HNSW
// ---------------------------------------------------------------------------

void LongTermMemory::init_hnsw(std::size_t dim) {
    if (dim == 0) return;

    if (hnsw_index_ && hnsw_dim_ != dim) reset_hnsw();
    if (hnsw_index_) return;

    hnsw_dim_ = dim;
    hnsw_max_elements_ = std::max<std::size_t>(1024, records_.size() + 256);

    hnsw_space_ = std::make_unique<hnswlib::InnerProductSpace>(dim);
    hnsw_index_ = std::make_unique<hnswlib::HierarchicalNSW<float>>(
        hnsw_space_.get(),
        hnsw_max_elements_,
        cfg_.hnsw.M,
        cfg_.hnsw.ef_construction);
    hnsw_index_->setEf(cfg_.hnsw.ef_search);
}

void LongTermMemory::reset_hnsw() {
    hnsw_index_.reset();
    hnsw_space_.reset();
    hnsw_dim_ = 0;
}

void LongTermMemory::rebuild_hnsw_locked() {
    reset_hnsw();
    if (records_.empty()) return;

    const std::size_t dim = records_[0].embedding.size();
    if (dim == 0) return;

    init_hnsw(dim);
    if (!hnsw_index_) return;

    for (std::size_t i = 0; i < records_.size(); ++i) {
        const auto& e = records_[i].embedding;
        if (e.size() != dim) continue;

        if (hnsw_index_->getCurrentElementCount() >= hnsw_index_->getMaxElements()) {
            hnsw_max_elements_ = std::max<std::size_t>(
                hnsw_max_elements_ * 2,
                hnsw_index_->getCurrentElementCount() + 256);
            hnsw_index_->resizeIndex(hnsw_max_elements_);
        }

        try {
            (void)hnsw_index_->addPoint(e.data(), (hnswlib::labeltype)i);
        } catch (const std::exception& ex) {
            spdlog::warn("[LTM] HNSW addPoint failed: {}", ex.what());
        }
    }
    hnsw_index_->setEf(cfg_.hnsw.ef_search);
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------
//
// memory.bin — append-only последовательность записей:
//   u32 magic    = 'LTM1'
//   u32 rec_size
//   u32 id
//   i64 created_at
//   u32 cat_len;  bytes category
//   u32 text_len; bytes text
//   u32 emb_len;  float[emb_len]
//
// При загрузке читаем до первой битой/неполной записи — переживает краш
// в середине append.

std::filesystem::path LongTermMemory::resolve_dir() const {
    // dir резолвим относительно «дома» (exeDir), чтобы заметки не терялись
    // при смене рабочей директории агента (WorkingDirectory::Set).
    std::error_code ec;
    const std::filesystem::path home = Core::Platform::ExecutableDir();
    const std::filesystem::path abs = (home / cfg_.dir).lexically_normal();
    if (std::filesystem::exists(abs, ec)) return abs;
    return std::filesystem::path(cfg_.dir);
}

void LongTermMemory::load() {
    if (!cfg_.enabled) return;

    const std::filesystem::path dir = resolve_dir();
    const std::filesystem::path path = dir / "memory.bin";

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        spdlog::debug("[LTM] no persisted memory at {}", path.string());
        return;
    }

    records_.clear();
    keyword_index_.clear();
    next_id_ = 1;
    physical_records_ = 0;

    std::vector<char> buf;
    std::size_t records_read = 0;

    while (true) {
        std::uint32_t magic = 0, rec_size = 0;
        in.read(reinterpret_cast<char*>(&magic), 4);
        if (!in || magic != kRecordMagic) break;
        in.read(reinterpret_cast<char*>(&rec_size), 4);
        if (!in) break;
        if (rec_size == 0 || rec_size > kMaxRecSize) break;

        buf.resize(rec_size);
        in.read(buf.data(), (std::streamsize)rec_size);
        if (in.gcount() != (std::streamsize)rec_size) break;

        std::size_t p = 0;
        auto need = [&](std::size_t n) { return p + n <= buf.size(); };
        auto u32 = [&]() { std::uint32_t v = 0; std::memcpy(&v, buf.data() + p, 4); p += 4; return v; };
        auto i64 = [&]() { std::int64_t  v = 0; std::memcpy(&v, buf.data() + p, 8); p += 8; return v; };

        if (!need(4 + 8 + 4 + 4 + 4)) break;

        Record rec;
        rec.id         = u32();
        rec.created_at = i64();

        std::uint32_t cat_len = u32();
        if (!need(cat_len)) break;
        rec.category.assign(buf.data() + p, cat_len);
        p += cat_len;

        std::uint32_t tx_len = u32();
        if (!need(tx_len)) break;
        rec.text.assign(buf.data() + p, tx_len);
        p += tx_len;

        std::uint32_t em_len = u32();
        if (!need((std::size_t)em_len * 4)) break;
        rec.embedding.resize(em_len);
        if (em_len) std::memcpy(rec.embedding.data(), buf.data() + p, (std::size_t)em_len * 4);
        p += (std::size_t)em_len * 4;

        if (rec.id >= next_id_) next_id_ = rec.id + 1;
        records_.push_back(std::move(rec));
        ++records_read;
    }

    physical_records_ = records_read;

    // Пересобрать keyword-индекс из живых записей.
    for (const auto& rec : records_) {
        for (const auto& t : tokenize(rec.text)) {
            if (t.size() < 2 || is_stopword(t)) continue;
            keyword_index_[t].push_back(rec.id);
        }
    }

    // Пересобрать HNSW из сохранённых эмбеддингов.
    rebuild_hnsw_locked();

    spdlog::info("[LTM] loaded {} memories ({} records in file) from {}",
                 records_.size(), physical_records_, path.string());

    // Автокомпактификация при старте.
    {
        std::lock_guard<std::mutex> lock(mutex_);
        (void)maybe_compact_locked();
    }
}

bool LongTermMemory::rewrite_all_locked() {
    if (!cfg_.enabled) return false;

    std::error_code ec;
    std::filesystem::create_directories(resolve_dir(), ec);
    if (ec) {
        spdlog::warn("[LTM] cannot create {}: {}", cfg_.dir, ec.message());
        return false;
    }

    const std::filesystem::path dir = resolve_dir();
    const auto target = dir / "memory.bin";
    const auto tmp    = dir / "memory.bin.tmp";

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            spdlog::warn("[LTM] cannot write {}", tmp.string());
            return false;
        }

        for (const auto& rec : records_) {
            const std::uint32_t cat_len = (std::uint32_t)rec.category.size();
            const std::uint32_t tx_len  = (std::uint32_t)rec.text.size();
            const std::uint32_t em_len  = (std::uint32_t)rec.embedding.size();
            const std::uint32_t rec_size =
                4 + 8 + 4 + cat_len + 4 + tx_len + 4 + em_len * 4;

            out.write(reinterpret_cast<const char*>(&kRecordMagic), 4);
            out.write(reinterpret_cast<const char*>(&rec_size), 4);
            out.write(reinterpret_cast<const char*>(&rec.id), 4);
            out.write(reinterpret_cast<const char*>(&rec.created_at), 8);
            out.write(reinterpret_cast<const char*>(&cat_len), 4);
            out.write(rec.category.data(), cat_len);
            out.write(reinterpret_cast<const char*>(&tx_len), 4);
            out.write(rec.text.data(), tx_len);
            out.write(reinterpret_cast<const char*>(&em_len), 4);
            out.write(reinterpret_cast<const char*>(rec.embedding.data()),
                      (std::streamsize)em_len * 4);
        }
        out.flush();
        if (!out) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }

    if (!atomic_replace(tmp, target)) {
        std::filesystem::remove(tmp, ec);
        spdlog::warn("[LTM] atomic_replace failed for {}", target.string());
        return false;
    }

    physical_records_ = records_.size();
    spdlog::debug("[LTM] rewrote {} records to {}", records_.size(), target.string());
    return true;
}

void LongTermMemory::append_record_locked(const Record& rec) {
    if (!cfg_.enabled) return;

    std::error_code ec;
    std::filesystem::create_directories(resolve_dir(), ec);
    if (ec) return;

    const std::filesystem::path path = resolve_dir() / "memory.bin";

    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (!out) {
        spdlog::warn("[LTM] cannot append to {}", path.string());
        return;
    }

    const std::uint32_t cat_len = (std::uint32_t)rec.category.size();
    const std::uint32_t tx_len  = (std::uint32_t)rec.text.size();
    const std::uint32_t em_len  = (std::uint32_t)rec.embedding.size();
    const std::uint32_t rec_size =
        4 + 8 + 4 + cat_len + 4 + tx_len + 4 + em_len * 4;

    out.write(reinterpret_cast<const char*>(&kRecordMagic), 4);
    out.write(reinterpret_cast<const char*>(&rec_size), 4);
    out.write(reinterpret_cast<const char*>(&rec.id), 4);
    out.write(reinterpret_cast<const char*>(&rec.created_at), 8);
    out.write(reinterpret_cast<const char*>(&cat_len), 4);
    out.write(rec.category.data(), cat_len);
    out.write(reinterpret_cast<const char*>(&tx_len), 4);
    out.write(rec.text.data(), tx_len);
    out.write(reinterpret_cast<const char*>(&em_len), 4);
    out.write(reinterpret_cast<const char*>(rec.embedding.data()),
              (std::streamsize)em_len * 4);

    out.flush();
    if (out) {
        ++physical_records_;
    }
}

bool LongTermMemory::maybe_compact_locked() {
    if (records_.size() >= physical_records_) return false;
    if (physical_records_ < cfg_.compact_min_records) return false;

    const double ratio = (records_.empty())
        ? (double)physical_records_
        : (double)physical_records_ / (double)records_.size();

    if (ratio < cfg_.compact_ratio) return false;

    spdlog::info("[LTM] compaction: {} physical -> {} live",
                 physical_records_, records_.size());
    return rewrite_all_locked();
}

void LongTermMemory::save() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled) return;
    (void)maybe_compact_locked();
}

bool LongTermMemory::compact() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled) return false;
    return rewrite_all_locked();
}

// ---------------------------------------------------------------------------
// Write
// ---------------------------------------------------------------------------

LongTermMemory::MemoryId LongTermMemory::remember(const std::string& text,
                                                  const std::string& category) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled) return 0;

    std::string body = trim(text);
    if (body.empty()) return 0;
    // Ограничение — по КОДИРОВКИМ ЕДИНИЦАМ (code points), а не по байтам:
    // иначе кириллица (2 байта/символ в UTF-8) в 2 раза меньше, чем у ASCII.
    if (body_chars(body) > cfg_.max_memory_bytes) {
        spdlog::warn("[LTM] memory too large: {} > {} bytes",
                     body.size(), cfg_.max_memory_bytes);
        return 0;
    }

    const std::string cat = normalize_category(
        category.empty() ? cfg_.default_category : category);

    std::vector<float> emb = l2_normalize(embed_text(body));
    if (emb.empty()) {
        spdlog::warn("[LTM] embedding failed, memory not saved");
        return 0;
    }

    Record rec;
    rec.id = next_id_++;
    rec.created_at = (std::int64_t)std::time(nullptr);
    rec.category = cat;
    rec.text = std::move(body);
    rec.embedding = std::move(emb);

    // HNSW: label = индекс в records_.
    const std::size_t label = records_.size();
    records_.push_back(rec);

    try {
        if (!hnsw_index_ || hnsw_dim_ != rec.embedding.size()) {
            reset_hnsw();
            init_hnsw(rec.embedding.size());
            // Пересобрать всё, что уже было.
            for (std::size_t i = 0; i + 1 < records_.size(); ++i) {
                const auto& e = records_[i].embedding;
                if (e.size() != hnsw_dim_) continue;
                if (hnsw_index_->getCurrentElementCount() >= hnsw_index_->getMaxElements()) {
                    hnsw_max_elements_ = std::max<std::size_t>(
                        hnsw_max_elements_ * 2,
                        hnsw_index_->getCurrentElementCount() + 256);
                    hnsw_index_->resizeIndex(hnsw_max_elements_);
                }
                (void)hnsw_index_->addPoint(e.data(), (hnswlib::labeltype)i);
            }
        } else {
            if (hnsw_index_->getCurrentElementCount() >= hnsw_index_->getMaxElements()) {
                hnsw_max_elements_ = std::max<std::size_t>(
                    hnsw_max_elements_ * 2,
                    hnsw_index_->getCurrentElementCount() + 256);
                hnsw_index_->resizeIndex(hnsw_max_elements_);
            }
            (void)hnsw_index_->addPoint(rec.embedding.data(),
                                        (hnswlib::labeltype)label);
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[LTM] HNSW addPoint failed: {}", ex.what());
    }

    // Keyword-индекс.
    for (const auto& t : tokenize(rec.text)) {
        if (t.size() < 2 || is_stopword(t)) continue;
        keyword_index_[t].push_back(rec.id);
    }

    // Персистентность: append-only.
    append_record_locked(rec);


    // try {
    //     spdlog::info("[LTM] remembered id={} category={} ({} chars)",
    //                  rec.id, cat, rec.text.size());
    // } catch (const std::exception&) {
    //     // Игнорируем: данные записаны, только информативный лог упал.
    // }
    return rec.id;
}

bool LongTermMemory::forget(MemoryId id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled || id == 0) return false;

    auto it = std::find_if(records_.begin(), records_.end(),
                           [&](const Record& r) { return r.id == id; });
    if (it == records_.end()) return false;

    // Убрать из keyword-индекса.
    for (auto kit = keyword_index_.begin(); kit != keyword_index_.end(); ) {
        auto& v = kit->second;
        v.erase(std::remove(v.begin(), v.end(), id), v.end());
        if (v.empty()) kit = keyword_index_.erase(kit);
        else ++kit;
    }

    records_.erase(it);

    // HNSW при удалении надо пересобрать — индексы сдвинулись.
    rebuild_hnsw_locked();

    // Файл перезапишем полностью: удаление редкое, компактификация тут ок.
    (void)rewrite_all_locked();

    spdlog::info("[LTM] forgot id={}", id);
    return true;
}

std::size_t LongTermMemory::forget_category(const std::string& category) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled) return 0;

    const std::string cat = normalize_category(category);

    const std::size_t before = records_.size();
    records_.erase(
        std::remove_if(records_.begin(), records_.end(),
                       [&](const Record& r) { return r.category == cat; }),
        records_.end());

    const std::size_t removed = before - records_.size();
    if (removed == 0) return 0;

    // Перестроить keyword-индекс целиком.
    keyword_index_.clear();
    for (const auto& rec : records_) {
        for (const auto& t : tokenize(rec.text)) {
            if (t.size() < 2 || is_stopword(t)) continue;
            keyword_index_[t].push_back(rec.id);
        }
    }

    rebuild_hnsw_locked();
    (void)rewrite_all_locked();

    spdlog::info("[LTM] forgot {} memories in category '{}'", removed, cat);
    return removed;
}

void LongTermMemory::clear() {
    std::lock_guard<std::mutex> lock(mutex_);

    records_.clear();
    keyword_index_.clear();
    embed_cache_.clear();
    reset_hnsw();
    next_id_ = 1;
    physical_records_ = 0;

    if (cfg_.enabled) {
        std::error_code ec;
        std::filesystem::remove(
            resolve_dir() / "memory.bin", ec);
    }
    spdlog::info("[LTM] cleared");
}

// ---------------------------------------------------------------------------
// Read
// ---------------------------------------------------------------------------

std::vector<LongTermMemory::Entry>
LongTermMemory::recall(const std::string& query,
                       int top_k,
                       const std::string& category) const {
    std::lock_guard<std::mutex> lock(mutex_);

    std::vector<SHam::LongTermMemory::Entry> out;
    if (!cfg_.enabled || records_.empty()) return out;

    int k = top_k > 0 ? top_k : cfg_.recall_k;
    if (k <= 0) return out;

    const std::string want_cat = category.empty()
        ? std::string{}
        : normalize_category(category);

    // 1. Эмбеддинг запроса.
    std::vector<float> q = l2_normalize(embed_text(query));

    // 2. Собрать кандидатов.
    struct Scored { std::size_t idx; float score; };
    std::vector<Scored> scored;

    const bool hnsw_ok = hnsw_index_ && !q.empty() &&
                         hnsw_dim_ == q.size();

    if (hnsw_ok) {
        hnsw_index_->setEf(cfg_.hnsw.ef_search);
        std::size_t want = std::min<std::size_t>(
            records_.size(),
            std::max<std::size_t>((std::size_t)k * 4, 64));
        auto result = hnsw_index_->searchKnn(q.data(), want);
        while (!result.empty()) {
            auto top = result.top();
            result.pop();
            float sim = 1.0f - top.first;
            if (sim < 0.0f) sim = 0.0f;
            scored.push_back({(std::size_t)top.second, sim});
        }
    } else {
        // Линейный fallback (индекс ещё не построен или размерности не совпали).
        scored.reserve(records_.size());
        for (std::size_t i = 0; i < records_.size(); ++i) {
            const auto& e = records_[i].embedding;
            if (e.empty() || e.size() != q.size()) continue;
            float dot = 0.0f;
            for (std::size_t j = 0; j < q.size(); ++j) dot += q[j] * e[j];
            if (dot < 0.0f) dot = 0.0f;
            scored.push_back({i, dot});
        }
    }

    // 3. Keyword-переранжирование.
    if (cfg_.hybrid.enabled) {
        std::unordered_map<std::string, int> q_counts;
        for (const auto& t : tokenize(query)) {
            if (t.size() < 2 || is_stopword(t)) continue;
            q_counts[t]++;
        }

        for (auto& s : scored) {
            const MemoryId id = records_[s.idx].id;
            float kw = 0.0f;
            for (const auto& kv : q_counts) {
                auto it = keyword_index_.find(kv.first);
                if (it == keyword_index_.end()) continue;
                const auto& ids = it->second;
                if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
                    kw += (float)kv.second * (float)cfg_.hybrid.keyword_weight;
                }
            }
            s.score += kw;
        }
    }

    // 4. Сортировка и отбор.
    std::sort(scored.begin(), scored.end(),
              [](const Scored& a, const Scored& b) { return a.score > b.score; });

    for (const auto& s : scored) {
        const Record& rec = records_[s.idx];
        if (!want_cat.empty() && rec.category != want_cat) continue;

        Entry e;
        e.id         = rec.id;
        e.text       = rec.text;
        e.category   = rec.category;
        e.created_at = (std::time_t)rec.created_at;
        e.score      = s.score;
        out.push_back(std::move(e));

        if ((int)out.size() >= k) break;
    }

    return out;
}

// ---------------------------------------------------------------------------
// New metadata methods
// ---------------------------------------------------------------------------

std::optional<SHam::LongTermMemory::Entry> LongTermMemory::get_by_id(MemoryId id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& rec : records_) {
        if (rec.id == id) {
            Entry e;
            e.id = rec.id;
            e.text = rec.text;
            e.category = rec.category;
            e.created_at = (std::time_t)rec.created_at;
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
    }
    return std::nullopt;
}

std::vector<SHam::LongTermMemory::Entry> LongTermMemory::recall_status(const std::string& query,
                                                  int top_k,
                                                  const std::string& status_filter) const {
    std::lock_guard<std::mutex> lock(mutex_);
    
    std::vector<SHam::LongTermMemory::Entry> result;
    std::string want_status = status_filter.empty() ? "" : status_filter;
    
    for (const auto& rec : records_) {
        if (!want_status.empty() && rec.status != want_status) continue;
        
        // Простой поиск по тексту (если query не пустой)
        if (!query.empty() && rec.text.find(query) == std::string::npos) {
            bool has_token = false;
            std::vector<std::string> tokens = tokenize(query);
            for (const auto& token : tokens) {
                if (rec.text.find(token) != std::string::npos) {
                    has_token = true;
                    break;
                }
            }
            if (!has_token) continue;
        }
        
        Entry e;
        e.id = rec.id;
        e.text = rec.text;
        e.category = rec.category;
        e.created_at = (std::time_t)rec.created_at;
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
        result.push_back(std::move(e));
        
        if ((int)result.size() >= top_k) break;
    }
    
    return result;
}

std::vector<SHam::LongTermMemory::Entry> LongTermMemory::recall_priority(const std::string& query,
                                                     int top_k,
                                                     const std::string& min_priority) const {
    std::lock_guard<std::mutex> lock(mutex_);
    
    // Приоритеты в порядке (низкий -> высокий)
    std::vector<std::string> priority_order = {"low", "medium", "high", "critical"};
    std::size_t min_idx = 0;
    for (std::size_t i = 0; i < priority_order.size(); ++i) {
        if (priority_order[i] == min_priority) {
            min_idx = i;
            break;
        }
    }
    
    std::vector<SHam::LongTermMemory::Entry> result;
    
    for (const auto& rec : records_) {
        // Найти индекс приоритета записи
        std::size_t rec_idx = 0;
        for (std::size_t i = 0; i < priority_order.size(); ++i) {
            if (priority_order[i] == rec.priority) {
                rec_idx = i;
                break;
            }
        }
        
        // Если приоритет меньше минимального — пропускаем
        if (rec_idx < min_idx) continue;
        
        // Простой поиск по тексту (если query не пустой)
        if (!query.empty() && rec.text.find(query) == std::string::npos) {
            bool has_token = false;
            std::vector<std::string> tokens = tokenize(query);
            for (const auto& token : tokens) {
                if (rec.text.find(token) != std::string::npos) {
                    has_token = true;
                    break;
                }
            }
            if (!has_token) continue;
        }
        
        Entry e;
        e.id = rec.id;
        e.text = rec.text;
        e.category = rec.category;
        e.created_at = (std::time_t)rec.created_at;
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
        result.push_back(std::move(e));
        
        if ((int)result.size() >= top_k) break;
    }
    
    return result;
}

std::vector<SHam::LongTermMemory::Entry> LongTermMemory::recall_tags(const std::string& query,
                                                int top_k,
                                                const std::vector<std::string>& required_tags) const {
    std::lock_guard<std::mutex> lock(mutex_);
    
    // Создаем индекс тегов для быстрого поиска
    std::unordered_set<MemoryId> matching_ids;
    for (const auto& tag : required_tags) {
        auto it = keyword_index_.find(tag);
        if (it != keyword_index_.end()) {
            for (MemoryId id : it->second) {
                matching_ids.insert(id);
            }
        }
    }
    
    // Если нет совпадений по тегам — возвращаем пустой список
    if (matching_ids.empty()) {
        return {};
    }
    
    // Фильтруем результаты по тегам и query
    std::vector<SHam::LongTermMemory::Entry> result;
    std::unordered_set<std::string> query_tokens_set;
    if (!query.empty()) {
        for (const auto& token : tokenize(query)) {
            query_tokens_set.insert(token);
        }
    }
    
    for (const auto& rec : records_) {
        if (matching_ids.find(rec.id) == matching_ids.end()) continue;
        
        // Проверка по query
        if (!query.empty() && rec.text.find(query) == std::string::npos) {
            bool has_token = false;
            for (const auto& token : query_tokens_set) {
                if (rec.text.find(token) != std::string::npos) {
                    has_token = true;
                    break;
                }
            }
            if (!has_token) continue;
        }
        
        Entry e;
        e.id = rec.id;
        e.text = rec.text;
        e.category = rec.category;
        e.created_at = (std::time_t)rec.created_at;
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
        result.push_back(std::move(e));
        
        if ((int)result.size() >= top_k) break;
    }
    
    return result;
}

std::vector<SHam::LongTermMemory::Entry> LongTermMemory::recall_referenced(MemoryId id,
                                                     int top_k,
                                                     const std::string& category) const {
    std::lock_guard<std::mutex> lock(mutex_);
    
    std::vector<SHam::LongTermMemory::Entry> result;
    
    // Находим все заметки, которые ссылаются на id (в references или required_by)
    for (const auto& rec : records_) {
        bool references_id = false;
        for (MemoryId ref_id : rec.references) {
            if (ref_id == id) {
                references_id = true;
                break;
            }
        }
        if (!references_id) {
            for (MemoryId req_id : rec.required_by) {
                if (req_id == id) {
                    references_id = true;
                    break;
                }
            }
        }
        
        if (!references_id) continue;
        
        if (!category.empty() && rec.category != category) continue;
        
        Entry e;
        e.id = rec.id;
        e.text = rec.text;
        e.category = rec.category;
        e.created_at = (std::time_t)rec.created_at;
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
        result.push_back(std::move(e));
        
        if ((int)result.size() >= top_k) break;
    }
    
    return result;
}

std::vector<SHam::LongTermMemory::Entry> LongTermMemory::recall_dependents(MemoryId id,
                                                     int top_k,
                                                     const std::string& category) const {
    std::lock_guard<std::mutex> lock(mutex_);
    
    std::vector<SHam::LongTermMemory::Entry> result;
    
    // Находим все заметки, которые зависят от id (в dependencies)
    for (const auto& rec : records_) {
        for (MemoryId dep_id : rec.dependencies) {
            if (dep_id == id) {
                if (!category.empty() && rec.category != category) continue;
                
                Entry e;
                e.id = rec.id;
                e.text = rec.text;
                e.category = rec.category;
                e.created_at = (std::time_t)rec.created_at;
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
                result.push_back(std::move(e));
                
                if ((int)result.size() >= top_k) break;
            }
        }
        if ((int)result.size() >= top_k) break;
    }
    
    return result;
}

// ---------------------------------------------------------------------------
// Stats
// ---------------------------------------------------------------------------

LongTermMemory::Stats LongTermMemory::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Stats s;
    s.memory_count    = records_.size();
    s.physical_records = physical_records_;
    std::unordered_set<std::string> cats;
    for (const auto& r : records_) {
        s.byte_count += r.text.size();
        cats.insert(r.category);
    }
    s.category_count = cats.size();
    return s;
}

} // namespace SHam
