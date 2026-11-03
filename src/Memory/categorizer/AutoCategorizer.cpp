#include "AutoCategorizer.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace SHam::Memory {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

} // namespace

AutoCategorizer::AutoCategorizer(std::string default_category)
    : default_category_(std::move(default_category)) {
    // Засеиваем базовые правила.
    add_rule("todo", "todo");
    add_rule("задача", "todo");
    add_rule("требование", "todo");
    add_rule("тз", "todo");

    add_rule("refactor", "refactor");
    add_rule("рефактор", "refactor");
    add_rule("рефакторинг", "refactor");

    add_rule("hint", "hint");
    add_rule("подсказка", "hint");
    add_rule("подсказ", "hint");

    add_rule("bug", "bugfix");
    add_rule("баг", "bugfix");
    add_rule("fix", "bugfix");
    add_rule("ошибка", "bugfix");

    add_rule("feature", "feature");
    add_rule("фича", "feature");
    add_rule("функция", "feature");
}

std::string AutoCategorizer::categorize(const std::string& text,
                                         const std::vector<std::string>& tags) const {
    // Сначала смотрим на теги.
    for (const auto& tag : tags) {
        auto it = keyword_to_category_.find(tag);
        if (it != keyword_to_category_.end()) return it->second;
    }

    // Потом по тексту.
    auto tokens = tokenize(text);
    for (const auto& tok : tokens) {
        auto it = keyword_to_category_.find(tok);
        if (it != keyword_to_category_.end()) return it->second;
    }

    return default_category_;
}

std::vector<std::string> AutoCategorizer::suggest_tags(const std::string& text) const {
    std::vector<std::string> tags;
    auto tokens = tokenize(text);
    std::unordered_set<std::string> seen;
    for (const auto& tok : tokens) {
        if (seen.insert(tok).second) {
            // Предлагаем теги, которые совпадают с ключевыми словами правил.
            if (keyword_to_category_.count(tok)) tags.push_back(tok);
        }
    }
    return tags;
}

void AutoCategorizer::add_rule(const std::string& keyword,
                                const std::string& category) {
    keyword_to_category_[to_lower(keyword)] = category;
}

void AutoCategorizer::set_default_category(const std::string& category) {
    default_category_ = category;
}

std::vector<std::string> AutoCategorizer::tokenize(const std::string& s) {
    std::vector<std::string> tokens;
    std::string cur;
    for (char c : s) {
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

} // namespace SHam::Memory