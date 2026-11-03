#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "MemoryEntry.h"

namespace SHam::Memory {

// Поставщик эмбеддингов. Абстракция над внешним эмбеддинг-сервисом или заглушкой.
// Принцип DIP: высокоуровневый поиск не знает, откуда берутся векторы.
class IEmbeddingProvider {
public:
    virtual ~IEmbeddingProvider() = default;

    // Сгенерировать эмбеддинг текста. Пустой вектор = ошибка / недоступен.
    virtual std::vector<float> embed(const std::string& text) const = 0;

    // Размерность вектора (нужна для инициализации HNSW).
    virtual std::size_t dimension() const = 0;

    // Доступен ли провайдер (сервис отвечает, ключ задан и т.п.).
    virtual bool available() const = 0;
};

} // namespace SHam::Memory