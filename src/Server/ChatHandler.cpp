#include "ChatHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Systems/ChatStore.h"
#include "Systems/ChatJson.h"
#include "Systems/ChatUtils.h"
#include "Core/SystemManager.h"

namespace SHam::Server {

void ChatHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    auto* store = m_systems->Get<SHam::Systems::ChatStore>();
    if (!store) {
        res.status = 500;
        res.set_content(nlohmann::json{{"error", "no_store"}}.dump(), "application/json");
        return;
    }

    // req.matches[1] only exists for regex routes with capture groups (e.g. /api/chats/:id).
    // For exact-path routes (e.g. /api/chats) req.matches is empty, so guard accordingly.
    std::string id;
    if (req.matches.size() > 1) id = req.matches[1];
    const std::string path = req.path;

    if (method == "GET" && path == "/api/chats") {
        // GET /api/chats
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& s : store->List()) {
            arr.push_back({
                {"id", s.id},
                {"title", s.title},
                {"updated_at", s.updated_at},
                {"folderId", s.folderId},
                {"message_count", s.message_count}
            });
        }
        res.status = 200;
        res.set_content(nlohmann::json{{"chats", arr}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "GET" && path.rfind("/api/chats/", 0) == 0 && path.find("/messages") == std::string::npos && path.find("/recent") == std::string::npos) {
        // GET /api/chats/:id
        auto chat = store->Get(id);
        if (!chat) {
            res.status = 404;
            res.set_content(nlohmann::json{{"error", "not_found"}, {"path", path}}.dump(), "application/json");
            return;
        }
        nlohmann::json out;
        out["id"] = chat->id;
        out["title"] = chat->title;
        out["created_at"] = chat->created_at;
        out["updated_at"] = chat->updated_at;
        out["folderId"] = chat->folderId;
        out["message_count"] = chat->messages.size();
        // Вложения — как в старом коде, чтобы UI получал полный пакет.
        nlohmann::json msgs = nlohmann::json::array();
        for (const auto& m : chat->messages)
            msgs.push_back(SHam::Systems::MessageToJson(m, "/uploads/"));
        out["messages"] = std::move(msgs);
        res.status = 200;
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "DELETE") {
        // DELETE /api/chats/:id
        bool ok = store->Delete(id);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "GET") {
        // GET /api/chats/:id/messages
        // limit из query "limit" (default 50)
        std::size_t limit = 50;
        auto it = req.params.find("limit");
        if (it != req.params.end()) {
            try { limit = static_cast<std::size_t>(std::stoul(it->second)); }
            catch (...) { limit = 50; }
        }
        auto msgs = store->GetPaginatedMessages(id, "", limit);
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& m : msgs) arr.push_back(SHam::Systems::MessageToJson(*m, "/uploads/"));
        res.status = 200;
        res.set_content(arr.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "GET") {
        // GET /api/chats/:id/recent
        // limit из query "limit" (default 20)
        std::size_t limit = 20;
        auto it = req.params.find("limit");
        if (it != req.params.end()) {
            try { limit = static_cast<std::size_t>(std::stoul(it->second)); }
            catch (...) { limit = 20; }
        }
        auto msgs = store->GetRecentMessages(id, limit);
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& m : msgs) arr.push_back(SHam::Systems::MessageToJson(*m, "/uploads/"));
        res.status = 200;
        res.set_content(arr.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "POST") {
        // POST /api/chats
        nlohmann::json body;
        try {
            body = nlohmann::json::parse(req.body);
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "invalid_json: " + std::string(e.what())}}.dump(), "application/json");
            return;
        }
        if (!body.is_object() || !body.contains("title")) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "missing_title"}}.dump(), "application/json");
            return;
        }
        std::string title = body.value("title", "");
        std::string folderId = body.value("folderId", "root");
        std::string id = store->Create(title, folderId.empty() ? "root" : folderId);
        if (id.empty()) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "create_failed"}}.dump(), "application/json");
            return;
        }
        nlohmann::json out;
        out["id"] = id;
        res.status = 201;
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    res.status = 405;
    res.set_content(nlohmann::json{{"error", "method not allowed"}, {"path", req.path}}.dump(), "application/json");
}

} // namespace SHam::Server
