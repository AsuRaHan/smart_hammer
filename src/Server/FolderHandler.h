#pragma once

#include "HttpHandler.h"

#include <nlohmann/json.hpp>
#include <httplib.h>

namespace SHam::Server {

// Обработчик /api/folders — CRUD для папок.
class FolderHandler : public HttpHandler {
public:
    explicit FolderHandler(Core::SystemContext& ctx) : HttpHandler(ctx) {}

    void Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) override;
};

} // namespace SHam::Server
