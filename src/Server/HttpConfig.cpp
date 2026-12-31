#include "Server/HttpConfig.h"

#include "Core/Config.h"

#include <spdlog/spdlog.h>
#include <system_error>

namespace SHam::Server {

namespace {

std::filesystem::path ResolveRelative(const std::string& raw, const std::filesystem::path& home) {
    std::error_code ec;
    auto p = home / raw;
    return p.lexically_normal();
}

} // namespace

std::filesystem::path HttpConfig::ResolveRoot(const std::filesystem::path& home) const {
    if (root.empty()) return {};
    std::error_code ec;
    auto p = home / root;
    if (!std::filesystem::is_directory(p, ec)) {
        return {};
    }
    return p.lexically_normal();
}

std::filesystem::path HttpConfig::ResolveUploadsRoot(const std::filesystem::path& home) const {
    if (uploadsRoot.empty()) return {};
    std::error_code ec;
    auto p = home / uploadsRoot;
    return p.lexically_normal();
}

HttpConfig LoadHttpConfig(Core::Config& cfg)
{
    HttpConfig c;
    c.enabled    = cfg.Get("http.enabled", true);
    c.host       = cfg.Get<std::string>("http.host", std::string("0.0.0.0"));
    c.port       = cfg.Get<int>("http.port", 8080);
    c.root       = cfg.Get<std::string>("http.root", std::string("web"));
    c.uploadsRoot = cfg.Get<std::string>("storage.chats_dir", std::string("data/chats"));

    if (c.port <= 0 || c.port > 65535) {
        spdlog::error("[Server] Invalid http.port: {}", c.port);
        c.port = 0;
    }
    return c;
}

} // namespace SHam::Server
