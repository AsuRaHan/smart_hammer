#pragma once

#include <string>
#include <vector>

#include "MemoryEntry.h"

namespace SHam::Memory {

// Автоматическая категоризация и тегирование по тексту заметки.
// Позволяет заменить ключевой подход на ML/ rule-based без изменения фасада.
class ICategorizer {
public:
    virtual ~ICategorizer() = default;

    // Определить категорию по тексту (и опциональным тегам).
    virtual std::string categorize(const std::string& text,
                                   const std::vector<std::string>& tags = {}) const = 0;

    // Предложить теги по тексту.
    virtual std::vector<std::string> suggest_tags(const std::string& text) const = 0;
};

} // namespace SHam::Memory