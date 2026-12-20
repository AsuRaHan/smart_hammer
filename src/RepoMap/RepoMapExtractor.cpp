#include "RepoMapExtractor.h"
#include <filesystem>
#include <set>
#include <mutex>

namespace SHam::Systems::RepoMap {
namespace {
const std::set<std::string>& SkippedDirs() {
    static const std::set<std::string> dirs = {
        "build", ".git", ".vs", "external", "node_modules", "data", "Release", "Debug",
        "x64", "x86", ".venv", ".vscode", ".idea", "obj", "out", "dist", "target",
        ".cache", "__pycache__",
    }; 
    return dirs;
}
} // namespace

bool RepoMapExtractor::IsSkippedDir(const std::string& name) {
    return SkippedDirs().count(name) > 0;
}

void RepoMapExtractor::build(const std::string& rootPath) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_extractors.clear();
    WalkDir(rootPath, ".", rootPath);
    m_valid.store(true);
}

void RepoMapExtractor::WalkDir(const std::string& root, const std::string& /*rel*/, const std::string& /*full*/) const {
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(
        root, std::filesystem::directory_options::skip_permission_denied, ec);
    std::filesystem::recursive_directory_iterator end;

    for (; it != end; it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        const auto& path = it->path();
        const std::string name = path.filename().string();
        if (it->is_directory(ec)) {
            if (IsSkippedDir(name)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        const std::string ext = path.extension().string();
        if (ext == ".cpp" || ext == ".h") {
            auto extractor = std::make_shared<CppExtractor>(path.string());
            extractor->parse();
            m_extractors.push_back(std::move(extractor));
        } else if (ext == ".js") {
            auto extractor = std::make_shared<JsExtractor>(path.string());
            extractor->parse();
            m_extractors.push_back(std::move(extractor));
        } else if (ext == ".php") {
            auto extractor = std::make_shared<PhpExtractor>(path.string());
            extractor->parse();
            m_extractors.push_back(std::move(extractor));
        }
    }
}

std::string RepoMapExtractor::render(const std::string& subpath, int maxTokens) const {
    std::string out;
    renderSubpath(subpath, out, maxTokens);
    return out;
}

void RepoMapExtractor::renderSubpath(const std::string& path, std::string& out, int maxTokens) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    out.clear();
    for (const auto& extractor : m_extractors) {
        std::string block = extractor->render(path, maxTokens);
        if (!block.empty()) {
            out += block;
            if (maxTokens > 0 && static_cast<int>(out.size() / 4) >= maxTokens) break;
        }
    }
}

void RepoMapExtractor::invalidateAll() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& extractor : m_extractors) {
        extractor->invalidate();
    }
    m_valid.store(false);
}

size_t RepoMapExtractor::totalEntryCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t total = 0;
    for (const auto& extractor : m_extractors) {
        total += (*extractor).entryCount();
    }
    return total;
}

} // namespace SHam::Systems::RepoMap