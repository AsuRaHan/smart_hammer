#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MemoryEntry.h"

namespace SHam::Memory {

// Векторный + ключевой индекс для поиска.
// Абстракция позволяет заменить HNSW на другое решение или добавить второй индекс.
class IMemoryIndex {
public:
    virtual ~IMemoryIndex() = default;

    // Добавить запись в индекс.
    virtual void add(MemoryId id, const std::vector<float>& embedding,
                     const std::string& text, const std::string& category) = 0;

    // Удалить запись из индекса.
    virtual void remove(MemoryId id) = 0;

    // Перестроить индекс из всех записей (после загрузки или компактификации).
    virtual void rebuild() = 0;

    // Поиск по эмбеддингу запроса + тексту (гибридно).
    virtual std::vector<SearchHit> search(
        const std::vector<float>& query_embedding,
        const std::string& query_text,
        int top_k,
        const std::string& category_filter) const = 0;

    // Число записей в индексе.
    virtual std::size_t size() const = 0;

    // Размерность эмбеддингов.
    virtual std::size_t dimension() const = 0;

    // Перезагрузить индекс из записей (вызывается после load / compact).
    virtual void load_records(const std::vector<Record>& records) = 0;
};

} // namespace SHam::Memory