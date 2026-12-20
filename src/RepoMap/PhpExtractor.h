#pragma once

#include "ILanguageExtractor.h"
#include "CppExtractor.h"
#include "tree_sitter/api.h"
#include <atomic>
#include <string>
#include <vector>

namespace SHam::Systems::RepoMap {

class PhpExtractor : public ILanguageExtractor {
public:
    explicit PhpExtractor(const std::string& filePath);
    ~PhpExtractor() override;

    bool parse();
    std::string name() const override { return "php"; }
    std::string render(const std::string& path, int maxTokens) const override;
    void invalidate() override;
    bool isValid() const override { return m_valid.load(std::memory_order_relaxed); }
    size_t entryCount() const override { return m_entries.size(); }
    const std::vector<Entry>& entries() const { return m_entries; }

private:
    std::vector<Entry> m_entries;
    std::atomic<bool> m_valid{true};
    std::string m_filePath;
    const TSLanguage* m_language = nullptr;
    TSParser* m_parser = nullptr;
};

} // namespace SHam::Systems::RepoMap
