#pragma once

#include "HttpHandler.h"

#include <nlohmann/json.hpp>
#include <httplib.h>

#include "Core/Config.h"

namespace SHam::Server {

// Обработчик /api/config/import — MergePatch конфига.
class ConfigImportHandler : public HttpHandler {
public:
    explicit ConfigImportHandler(Core::SystemContext& ctx) : HttpHandler(ctx) {}

    void Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) override;
};

} // namespace SHam::Server
