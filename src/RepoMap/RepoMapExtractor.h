#pragma once
#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>
#include <memory>
#include "CppExtractor.h"
#include "JsExtractor.h"
#include "PhpExtractor.h"

namespace SHam::Systems::RepoMap {
class RepoMapExtractor {
public:
    void build(const std::string& rootPath) const;
    std::string render(const std::string& subpath, int maxTokens) const;
    void renderSubpath(const std::string& path, std::string& out, int maxTokens) const;
    void invalidateAll() const;
    bool isValid() const { return m_valid.load(std::memory_order_relaxed); }
    
    
    void setEnabled(bool enabled) { m_enabled = enabled; }
    bool isEnabled() const { return m_enabled; }
    std::string name() const { return "cpp"; }
    const std::vector<std::shared_ptr<ILanguageExtractor>>& extractors() const { return m_extractors; }
    size_t totalEntryCount() const;

private:
    static bool IsSkippedDir(const std::string& name);
    void WalkDir(const std::string& root, const std::string& rel, const std::string& full) const;
    mutable std::vector<std::shared_ptr<ILanguageExtractor>> m_extractors;
    mutable std::mutex m_mutex;
    mutable std::atomic<bool> m_valid{false};
    bool m_enabled = true;
};
}  // namespace SHam::Systems::RepoMap
