#include "Server/HttpRouter.h"

#include <httplib.h>

#include <spdlog/spdlog.h>

namespace SHam::Server {

// --- Route registration ---

void HttpRouter::Get(const std::string& path,
                     std::function<void(const httplib::Request&, httplib::Response&)> handler)
{
    m_routes.push_back({"GET", path, std::move(handler)});
}

void HttpRouter::Post(const std::string& path,
                      std::function<void(const httplib::Request&, httplib::Response&)> handler)
{
    m_routes.push_back({"POST", path, std::move(handler)});
}

void HttpRouter::Patch(const std::string& path,
                       std::function<void(const httplib::Request&, httplib::Response&)> handler)
{
    m_routes.push_back({"PATCH", path, std::move(handler)});
}

void HttpRouter::Delete(const std::string& path,
                        std::function<void(const httplib::Request&, httplib::Response&)> handler)
{
    m_routes.push_back({"DELETE", path, std::move(handler)});
}

void HttpRouter::Set(const std::string& method, const std::string& path,
                     std::function<void(const httplib::Request&, httplib::Response&)> handler)
{
    m_routes.push_back({method, path, std::move(handler)});
}

std::vector<HttpRouter::Route>::const_iterator HttpRouter::FindRoute(const std::string& method,
                                                         const std::string& path) const
{
    // Точные пути.
    for (size_t i = 0; i < m_routes.size(); ++i) {
        if (m_routes[i].method == method && m_routes[i].path == path) {
            return m_routes.begin() + i;
        }
    }
    // Regex пути (паттерны начинаются с '/' и содержат ':' для параметров).
    for (size_t i = 0; i < m_routes.size(); ++i) {
        if (m_routes[i].method != method) continue;
        const auto& p = m_routes[i].path;
        if (p.empty() || p[0] != '/') continue;
        try {
            if (std::regex_match(path, std::regex(p))) {
                return m_routes.begin() + i;
            }
        } catch (const std::regex_error&) {
            // Пропускаем невалидные шаблоны.
        }
    }
    return m_routes.end();
}

// --- Mount ---

void HttpRouter::Mount(httplib::Server& server)
{
    for (const auto& route : m_routes) {
        const auto& method = route.method;
        const auto& path   = route.path;
        auto handler = route.handler;

        if (method == "GET") {
            server.Get(path, handler);
        } else if (method == "POST") {
            server.Post(path, handler);
        } else if (method == "PATCH") {
            server.Patch(path, handler);
        } else if (method == "DELETE") {
            server.Delete(path, handler);
        } else {
            spdlog::warn("[Server] HttpRouter::Mount: неизвестный метод {} для path {}", method, path);
        }
    }
}

} // namespace SHam::Server
