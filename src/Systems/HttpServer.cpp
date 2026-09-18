#include "Systems/HttpServer.h"

#include "Core/Config.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <system_error>

namespace SHam::Systems {

// --- Определение делетера: здесь httplib::Server полный ---
void HttpServerDeleter::operator()(httplib::Server* p) const noexcept
{
    delete p;
}

HttpServer::~HttpServer()
{
    Shutdown();
}

bool HttpServer::Init(Core::SystemContext& ctx)
{
    if (!ctx.config.Get<bool>("http.enabled", true)) {
        spdlog::info("[HttpServer] Disabled in config");
        return true;
    }

    m_host = ctx.config.Get<std::string>("http.host", "0.0.0.0");
    m_port = ctx.config.Get<int>("http.port", 8080);
    if (m_port <= 0 || m_port > 65535) {
        spdlog::error("[HttpServer] Invalid http.port: {}", m_port);
        return false;
    }

    const std::string rootStr = ctx.config.Get<std::string>("http.root", "web");
    if (!rootStr.empty()) {
        m_root = std::filesystem::absolute(rootStr).lexically_normal();
    }

    // Было: m_server = std::make_unique<httplib::Server>();
    // make_unique создаёт unique_ptr с default_delete, а нам нужен свой.
    m_server.reset(new httplib::Server());

    if (!rootStr.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_directory(m_root, ec)) {
            spdlog::error("[HttpServer] Web root is not a directory: {}",
                          m_root.string());
            return false;
        }
        if (!m_server->set_mount_point("/", m_root.string())) {
            spdlog::error("[HttpServer] Failed to mount {} as /", m_root.string());
            return false;
        }
        spdlog::info("[HttpServer] Serving static from {}", m_root.string());
    } else {
        spdlog::warn("[HttpServer] http.root is empty — static serving disabled");
    }

    m_server->Get("/api/health", [](const httplib::Request&, httplib::Response& res) {
        nlohmann::json j = {{"status", "ok"}};
        res.set_content(j.dump(), "application/json");
    });

    m_server->set_error_handler([](const httplib::Request& req, httplib::Response& res) {
        if (res.status != 404) return;

        if (req.path.starts_with("/api")) {
            nlohmann::json j = {
                {"error", "not_found"},
                {"path",  req.path}
            };
            res.set_content(j.dump(), "application/json");
        } else {
            res.set_content("404 Not Found: " + req.path + "\n", "text/plain");
        }
    });

    if (!m_server->bind_to_port(m_host, m_port)) {
        spdlog::error("[HttpServer] Failed to bind {}:{}", m_host, m_port);
        m_server.reset();
        return false;
    }

    m_thread = std::jthread([this](std::stop_token) {
        spdlog::info("[HttpServer] Listening on {}:{}", m_host, m_port);
        m_server->listen_after_bind();
        spdlog::info("[HttpServer] Listener stopped");
    });

    return true;
}

void HttpServer::Shutdown()
{
    if (m_server) m_server->stop();
    if (m_thread.joinable()) m_thread.join();
    m_server.reset();
}

} // namespace SHam::Systems