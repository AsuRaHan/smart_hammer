#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "../ICategorizer.h"

namespace SHam::Memory {

// Авто-категоризация на основе ключевых слов.
// Можно заменить на ML-модель без изменения интерфейса.
class AutoCategorizer : public ICategorizer {
public:
    explicit AutoCategorizer(std::string default_category = "general");

    std::string categorize(const std::string& text,
                           const std::vector<std::string>& tags = {}) const override;

    std::vector<std::string> suggest_tags(const std::string& text) const override;

    // Добавить/обновить правило: ключевое слово -> категория.
    void add_rule(const std::string& keyword, const std::string& category);
    void set_default_category(const std::string& category);

private:
    std::unordered_map<std::string, std::string> keyword_to_category_;
    std::string default_category_;

    static std::vector<std::string> tokenize(const std::string& s);
};

} // namespace SHam::Memory