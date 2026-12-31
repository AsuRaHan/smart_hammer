#include "Server/HttpServer.h"

#include "Core/Config.h"
#include "Core/SystemManager.h"
#include "Server/HttpHandlers.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <cstddef>
#include <cstdlib>
#include <system_error>

#include <filesystem>

#include <memory>

namespace SHam::Server {

// --- Deleter ---
void HttpServer::HttpServerDeleter::operator()(httplib::Server* p) const noexcept
{
    delete p;
}

HttpServer::~HttpServer() {
    Shutdown();
}

bool HttpServer::Init(Core::SystemContext& ctx) {
    // Валидные указатели на long-lived объекты SystemManager и Config.
    // Не храним SystemContext* — это локальная переменная в SystemManager::InitAll(),
    // которая уничтожается после возврата → use-after-free.
    m_systems = &ctx.systems;
    m_cfg     = &ctx.config;

    m_cfgParsed = SHam::Server::LoadHttpConfig(ctx.config);
    if (!m_cfgParsed.enabled) {
        spdlog::info("[HttpServer] Disabled in config");
        return true;
    }

    if (m_cfgParsed.port <= 0 || m_cfgParsed.port > 65535) {
        spdlog::error("[HttpServer] Invalid http.port: {}", m_cfgParsed.port);
        return false;
    }

    // Монтирование статических файлов — создаём m_server всегда (как в старой версии).
    m_server.reset(new httplib::Server());

    // / — статический root.
    if (auto root = m_cfgParsed.ResolveRoot(ctx.config.Home()); !root.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec)) {
            spdlog::error("[HttpServer] Web root is not a directory: {}", root.string());
            return false;
        }
        if (!m_server->set_mount_point("/", root.string())) {
            spdlog::error("[HttpServer] Failed to mount {} as /", root.string());
            return false;
        }
        spdlog::info("[HttpServer] Serving static from {}", root.string());
    } else {
        spdlog::warn("[HttpServer] http.root empty — static serving disabled");
    }

    // /uploads -> data/<chats>/uploads
    if (auto uploads = m_cfgParsed.ResolveUploadsRoot(ctx.config.Home()); !uploads.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_directory(uploads, ec)) {
            spdlog::warn("[HttpServer] Failed to mount /uploads at '{}'", uploads.string());
        } else {
            if (!m_server->set_mount_point("/uploads", uploads.string())) {
                spdlog::warn("[HttpServer] Failed to mount /uploads at '{}'", uploads.string());
            } else {
                spdlog::info("[HttpServer] /uploads -> {} (from config storage.chats_dir)", uploads.string());
            }
        }
    }

    // Роутер и хендлеры.
    m_router = std::make_shared<HttpRouter>();

    // Регистрируем эндпоинты через HttpHandlers::CreateHandlers.
    // (Хендлеры сами регистрируют маршруты через ссылку на router.)
    auto handlers = CreateHandlers(ctx, *m_router);
    (void)handlers;

    // Mount routes onto the server.
    m_router->Mount(*m_server);

    // Bind.
    if (!m_server->bind_to_port(m_cfgParsed.host, m_cfgParsed.port)) {
        spdlog::error("[HttpServer] Failed to bind {}:{}", m_cfgParsed.host, m_cfgParsed.port);
        m_server.reset();
        return false;
    }

    m_thread = std::jthread([this](std::stop_token) {
        spdlog::info("[HttpServer] Listening on {}:{}", m_cfgParsed.host, m_cfgParsed.port);
        m_server->listen_after_bind();
        spdlog::info("[HttpServer] Listener stopped");
    });

    return true;
}

void HttpServer::Shutdown() {
    if (m_server) m_server->stop();
    if (m_thread.joinable()) m_thread.join();
    m_server.reset();
}

} // namespace SHam::Server
