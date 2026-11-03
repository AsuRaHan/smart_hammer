#pragma once

#include <spdlog/spdlog.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../IMemoryStorage.h"

namespace SHam::Memory {

// Append-only бинарное хранилище записей.
// Формат: заголовок (magic, версия) + записи. Удалённые помечаются флагом.
// Компактификация перезаписывает файл только живыми записями.
class AppendOnlyStorage : public IMemoryStorage {
public:
    explicit AppendOnlyStorage(std::string dir);

    bool load() override;
    bool save() override;

    MemoryId append(const Record& rec) override;
    bool update(MemoryId id, const Record& rec) override;
    bool remove(MemoryId id) override;

    std::vector<Record> all_records() const override;
    std::optional<Record> get(MemoryId id) const override;

    bool compact() override;
    std::size_t physical_record_count() const override { return physical_records_; }

private:
    static constexpr std::uint32_t kMagic = 0x4D544D31u; // 'MTM1' (новый формат)
    static constexpr std::uint32_t kVersion = 1;

    struct FileHeader {
        std::uint32_t magic = kMagic;
        std::uint32_t version = kVersion;
        std::uint64_t record_count = 0;
        std::uint64_t next_id = 1;
    };

    // Запись в файле: флаг "жив/мёртв", длина JSON, JSON-данные.
    struct StoredRecord {
        bool alive = true;
        std::string json;
    };

    std::filesystem::path dir_;
    std::filesystem::path path_;
    MemoryId next_id_ = 1;
    std::size_t physical_records_ = 0;
    std::vector<Record> records_;
    std::unordered_map<MemoryId, std::size_t> id_to_index_;  // id -> индекс в records_

    std::string serialize(const Record& rec) const;
    Record deserialize(const std::string& json) const;
    bool rewrite_all_locked();
    void ensure_dir();
};

} // namespace SHam::Memory