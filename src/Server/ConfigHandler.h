#pragma once

#include "HttpHandler.h"

#include <nlohmann/json.hpp>
#include <httplib.h>

namespace SHam::Server {

// Обработчик /api/config (GET и POST).
class ConfigHandler : public HttpHandler {
public:
    explicit ConfigHandler(Core::SystemContext& ctx) : HttpHandler(ctx) {}

    void Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) override;
};

} // namespace SHam::Server
