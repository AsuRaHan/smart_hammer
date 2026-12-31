#pragma once

#include <functional>
#include <memory>
#include <regex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Core/System.h"

#include <httplib.h>

namespace SHam::Server {

// Роутер HTTP-запросов. Регистрирует эндпоинты и передаёт их httplib::Server.
class HttpRouter {
public:
    // GET /api/health
    void Get(const std::string& path,
             std::function<void(const httplib::Request&, httplib::Response&)> handler);

    // POST /api/config
    void Post(const std::string& path,
              std::function<void(const httplib::Request&, httplib::Response&)> handler);

    // PATCH /api/folders/:id
    void Patch(const std::string& path,
              std::function<void(const httplib::Request&, httplib::Response&)> handler);

    // DELETE /api/folders/:id
    void Delete(const std::string& path,
               std::function<void(const httplib::Request&, httplib::Response&)> handler);

    // ANY метод для wildcard-эндпоинта (оставлен для совместимости).
    void Set(const std::string& method, const std::string& path,
             std::function<void(const httplib::Request&, httplib::Response&)> handler);

    // Регистрирует все эндпоинты на сервере. Вызывается один раз в Init().
    void Mount(httplib::Server& server);

private:
    struct Route {
        std::string method;       // "GET", "POST", "PATCH", "DELETE" или "" (ANY)
        std::string path;         // "/api/health" или regex-шаблон
        std::function<void(const httplib::Request&, httplib::Response&)> handler;
    };

    std::vector<Route> m_routes;

    // Найдёт индекс роута по методу и пути. Возвращает end().
    std::vector<Route>::const_iterator FindRoute(const std::string& method,
                                                 const std::string& path) const;
};

} // namespace SHam::Server
