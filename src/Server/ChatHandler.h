#pragma once

#include "HttpHandler.h"

#include <nlohmann/json.hpp>
#include <httplib.h>

namespace SHam::Server {

// Обработчик /api/chats — CRUD для чатов и их истории.
class ChatHandler : public HttpHandler {
public:
    explicit ChatHandler(Core::SystemContext& ctx) : HttpHandler(ctx) {}

    void Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) override;
};

} // namespace SHam::Server
