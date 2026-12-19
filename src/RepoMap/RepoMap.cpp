#include "RepoMap.h"

namespace SHam::Systems::RepoMap {
RepoMap::RepoMap() = default;
RepoMap::~RepoMap() = default;

void RepoMap::build(const std::string& root) const {
    m_extractor.build(root);
}

std::string RepoMap::render(const std::string& subpath) const {
    if (!m_config.enabled) return "";
    std::string out;
    renderSubpath(subpath, out);
    return out;
}

void RepoMap::renderSubpath(const std::string& path, std::string& out) const {
    m_extractor.renderSubpath(path, out, m_config.maxTokens);
}

void RepoMap::invalidate() {
    m_extractor.invalidateAll();
}

}  // namespace SHam::Systems::RepoMap
