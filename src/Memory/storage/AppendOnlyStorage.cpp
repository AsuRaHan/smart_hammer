#include "AppendOnlyStorage.h"

#include "Core/Log.h"
#include "Memory/storage/Base64.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>

namespace SHam::Memory {

// Кодируем embedding в base64, чтобы он влез в JSON-строку (вектор float[] в
// JSON нельзя хранить напрямую). Пустой embedding -> пустая строка.
static std::string embed_to_b64(const std::vector<float>& v) {
    if (v.empty()) return {};
    return Base64::encode_float(v.data(), static_cast<int>(v.size()));
}

static std::vector<float> b64_to_embed(const std::string& s) {
    if (s.empty()) return {};
    return Base64::decode_float(s);
}

AppendOnlyStorage::AppendOnlyStorage(std::string dir)
    : dir_(std::move(dir)), path_(dir_ / "memory.bin") {}

void AppendOnlyStorage::ensure_dir() {
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
}

std::string AppendOnlyStorage::serialize(const Record& rec) const {
    nlohmann::json j;
    j["id"] = rec.id;
    j["created_at"] = rec.created_at;
    j["updated_at"] = rec.updated_at;
    j["category"] = rec.category;
    j["text"] = rec.text;
    j["tags"] = rec.tags;
    j["references"] = rec.references;
    j["dependencies"] = rec.dependencies;
    j["required_by"] = rec.required_by;
    j["status"] = rec.status;
    j["priority"] = rec.priority;
    j["source"] = rec.source;
    j["project"] = rec.project;
    j["branch"] = rec.branch;
    j["commit_hash"] = rec.commit_hash;
    j["embedding_b64"] = embed_to_b64(rec.embedding);
    return j.dump();
}

Record AppendOnlyStorage::deserialize(const std::string& json) const {
    Record rec;
    try {
        auto j = nlohmann::json::parse(json);
        rec.id = j.value("id", 0u);
        rec.created_at = j.value("created_at", std::int64_t{0});
        rec.updated_at = j.value("updated_at", std::int64_t{0});
        rec.category = j.value("category", std::string{});
        rec.text = j.value("text", std::string{});
        rec.tags = j.value("tags", std::vector<std::string>{});
        rec.references = j.value("references", std::vector<MemoryId>{});
        rec.dependencies = j.value("dependencies", std::vector<MemoryId>{});
        rec.required_by = j.value("required_by", std::vector<MemoryId>{});
        rec.status = j.value("status", std::string{Status::kActive});
        rec.priority = j.value("priority", std::string{Priority::kMedium});
        rec.source = j.value("source", std::string{Source::kManual});
        rec.project = j.value("project", std::string{});
        rec.branch = j.value("branch", std::string{});
        rec.commit_hash = j.value("commit_hash", std::string{});
        // Эмбеддинг восстанавливаем из base64 (если размер не совпадает с dim_,
        // HNSW пропустит его при rebuild — см. add()).
        rec.embedding = b64_to_embed(j.value("embedding_b64", std::string{}));
    } catch (const std::exception& e) {
        spdlog::warn("[AppendOnlyStorage] deserialize error: {}", e.what());
    }
    return rec;
}

bool AppendOnlyStorage::load() {
    records_.clear();
    id_to_index_.clear();
    next_id_ = 1;
    physical_records_ = 0;

    std::ifstream in(path_, std::ios::binary);
    if (!in) return true;

    FileHeader header;
    in.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!in || header.magic != kMagic || header.version != kVersion) {
        spdlog::warn("[AppendOnlyStorage] invalid header, starting fresh");
        return true;
    }

    next_id_ = header.next_id;

    while (in) {
        std::uint8_t alive_flag = 0;
        std::uint32_t json_len = 0;
        in.read(reinterpret_cast<char*>(&alive_flag), 1);
        in.read(reinterpret_cast<char*>(&json_len), 4);
        if (!in) break;

        std::string json(json_len, '\0');
        in.read(json.data(), json_len);
        if (!in) break;

        physical_records_++;
        if (alive_flag) {
            Record rec = deserialize(json);
            if (rec.id != 0) {
                id_to_index_[rec.id] = records_.size();
                records_.push_back(std::move(rec));
                next_id_ = std::max(next_id_, rec.id + 1);
            }
        }
    }

    spdlog::info("[AppendOnlyStorage] loaded {} live records from {} physical",
                 records_.size(), physical_records_);
    return true;
}

bool AppendOnlyStorage::save() {
    return rewrite_all_locked();
}

MemoryId AppendOnlyStorage::append(const Record& rec) {
    ensure_dir();

    std::error_code ec;
    auto sz = std::filesystem::file_size(path_, ec);
    const bool fresh = ec || sz < sizeof(FileHeader);   // файла нет или он без заголовка

    MemoryId id = next_id_++;
    physical_records_++;

    Record r = rec;
    r.id = id;
    r.created_at = rec.created_at ? rec.created_at
                                  : static_cast<std::int64_t>(std::time(nullptr));
    r.updated_at = r.created_at;
    id_to_index_[id] = records_.size();
    records_.push_back(r);

    if (fresh) {
        // Единый путь: заголовок + все живые записи. Лечит и «файла нет»,
        // и «файл без заголовка после прошлого рестарта».
        if (!rewrite_all_locked()) {
            records_.pop_back();
            id_to_index_.erase(id);
            physical_records_--;
            return 0;
        }
        return id;
    }

    // Инкрементальный append — только если заголовок уже на месте.
    std::ofstream out(path_, std::ios::binary | std::ios::app);
    if (!out) { spdlog::error("[AppendOnlyStorage] cannot append"); return 0; }
    std::string json = serialize(r);
    std::uint8_t alive = 1;
    std::uint32_t len = static_cast<std::uint32_t>(json.size());
    out.write(reinterpret_cast<const char*>(&alive), 1);
    out.write(reinterpret_cast<const char*>(&len), 4);
    out.write(json.data(), len);
    out.flush();
    if (!out) return 0;
    return id;
}

bool AppendOnlyStorage::update(MemoryId id, const Record& rec) {
    auto it = id_to_index_.find(id);
    if (it == id_to_index_.end()) return false;

    records_[it->second] = rec;
    records_[it->second].id = id;
    return rewrite_all_locked();
}

bool AppendOnlyStorage::remove(MemoryId id) {
    auto it = id_to_index_.find(id);
    if (it == id_to_index_.end()) return false;
    id_to_index_.erase(it);
    records_.erase(records_.begin() + it->second);
    id_to_index_.clear();
    for (std::size_t i = 0; i < records_.size(); ++i) {
        id_to_index_[records_[i].id] = i;
    }
    return rewrite_all_locked();
}

std::vector<Record> AppendOnlyStorage::all_records() const {
    return records_;
}

std::optional<Record> AppendOnlyStorage::get(MemoryId id) const {
    auto it = id_to_index_.find(id);
    if (it == id_to_index_.end()) return std::nullopt;
    return records_[it->second];
}

bool AppendOnlyStorage::compact() {
    return rewrite_all_locked();
}

bool AppendOnlyStorage::rewrite_all_locked() {
    ensure_dir();

    const auto tmp = path_.string() + ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
        spdlog::error("[AppendOnlyStorage] cannot create tmp file {}", tmp);
        return false;
    }

    FileHeader header;
    header.record_count = records_.size();
    header.next_id = next_id_;
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));

    for (const auto& rec : records_) {
        std::string json = serialize(rec);
        std::uint8_t alive = 1;
        std::uint32_t len = static_cast<std::uint32_t>(json.size());
        out.write(reinterpret_cast<const char*>(&alive), 1);
        out.write(reinterpret_cast<const char*>(&len), 4);
        out.write(json.data(), len);
    }

    out.flush();
    out.close();

    if (!out) {
        spdlog::error("[AppendOnlyStorage] write error during compaction");
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return false;
    }

    std::error_code ec;
    std::filesystem::rename(tmp, path_, ec);
    if (ec) {
        ec.clear();
        std::filesystem::remove(path_, ec);
        ec.clear();
        std::filesystem::rename(tmp, path_, ec);
    }

    physical_records_ = records_.size();
    spdlog::debug("[AppendOnlyStorage] compacted: {} records", records_.size());
    return !ec;
}

} // namespace SHam::Memory
