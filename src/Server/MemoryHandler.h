#pragma once

#include "HttpHandler.h"

#include <nlohmann/json.hpp>
#include <httplib.h>

namespace SHam::Server {

// Обработчик /api/memory — доступ к долговременной памяти.
class MemoryHandler : public HttpHandler {
public:
    explicit MemoryHandler(Core::SystemContext& ctx) : HttpHandler(ctx) {}

    void Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) override;
};

} // namespace SHam::Server
