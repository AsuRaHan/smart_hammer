#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "../IEmbeddingProvider.h"

namespace SHam::Memory {

// Провайдер без эмбеддингов — используется, когда сервис недоступен.
// Поиск тогда работает только по ключевым словам.
class NullEmbeddingProvider : public IEmbeddingProvider {
public:
    std::vector<float> embed(const std::string& /*text*/) const override { return {}; }
    std::size_t dimension() const override { return 0; }
    bool available() const override { return false; }
};

} // namespace SHam::Memory