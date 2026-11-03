#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MemoryEntry.h"

namespace SHam::Memory {

// Хранилище записей — append-only лог с компактификацией.
// Абстракция позволяет заменить бинарный лог на SQLite/JSON без изменения фасада.
class IMemoryStorage {
public:
    virtual ~IMemoryStorage() = default;

    // Загрузить все живые записи из хранилища.
    virtual bool load() = 0;

    // Сохранить все живые записи (принудительная синхронизация).
    virtual bool save() = 0;

    // Добавить новую запись (возвращает присвоенный id).
    virtual MemoryId append(const Record& rec) = 0;

    // Обновить существующую запись по id.
    virtual bool update(MemoryId id, const Record& rec) = 0;

    // Пометить запись как удалённую (мягкое удаление, компактификация удалит физически).
    virtual bool remove(MemoryId id) = 0;

    // Получить все записи (включая удалённые — для перестроения индекса).
    virtual std::vector<Record> all_records() const = 0;

    // Получить одну запись по id.
    virtual std::optional<Record> get(MemoryId id) const = 0;

    // Компактификация: перезаписать файл только живыми записями.
    virtual bool compact() = 0;

    // Число физических записей в файле.
    virtual std::size_t physical_record_count() const = 0;
};

} // namespace SHam::Memory