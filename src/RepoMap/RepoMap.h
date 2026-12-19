#pragma once
#include <string>
#include "RepoMapExtractor.h"

namespace SHam::Systems::RepoMap {
struct RepoMapConfig {
    bool enabled = true;
    int maxTokens = 1500;
};

class RepoMap {
public:
    RepoMap();
    ~RepoMap();

    void build(const std::string& root = ".") const;
    std::string render(const std::string& subpath = ".") const;
    void renderSubpath(const std::string& path, std::string& out) const;
    void invalidate();
    bool isEnabled() const { return m_config.enabled; }
    void setEnabled(bool enabled) { m_config.enabled = enabled; }
    int maxTokens() const { return m_config.maxTokens; }
    void setMaxTokens(int t) { m_config.maxTokens = t; }

    RepoMapExtractor& extractor() { return m_extractor; }
    const RepoMapExtractor& extractor() const { return m_extractor; }
    size_t getTotalEntryCount() const { return m_extractor.totalEntryCount(); }

private:
    RepoMapExtractor m_extractor;
    RepoMapConfig m_config;
};
}  // namespace SHam::Systems::RepoMap
