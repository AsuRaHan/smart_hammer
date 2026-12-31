#include "FolderHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Systems/ChatStore.h"

namespace SHam::Server {

void FolderHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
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

    if (method == "GET") {
        // GET /api/folders/:id
        auto f = store->GetFolder(id);
        if (!f) {
            res.status = 404;
            res.set_content(nlohmann::json{{"error", "not_found"}, {"path", "/api/folders/" + id}}.dump(), "application/json");
            return;
        }
        nlohmann::json out;
        out["id"] = f->id;
        out["name"] = f->name;
        out["parentId"] = f->parentId;
        out["created_at"] = f->created_at;
        out["updated_at"] = f->updated_at;
        res.status = 200;
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "DELETE") {
        // DELETE /api/folders/:id
        if (id == "root") {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "cannot_delete_root"}, {"path", "/api/folders/" + id}}.dump(), "application/json");
            return;
        }
        bool ok = store->DeleteFolder(id);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "PATCH") {
        // PATCH /api/folders/:id
        auto f = store->GetFolder(id);
        if (!f) {
            res.status = 404;
            res.set_content(nlohmann::json{{"error", "not_found"}, {"path", "/api/folders/" + id}}.dump(), "application/json");
            return;
        }
        nlohmann::json body;
        try {
            body = nlohmann::json::parse(req.body);
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "invalid_json: " + std::string(e.what())}, {"path", "/api/folders/" + id}}.dump(), "application/json");
            return;
        }
        if (!body.contains("name")) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "missing_name"}, {"path", "/api/folders/" + id}}.dump(), "application/json");
            return;
        }
        std::string newName = body.value("name", "");
        bool ok = store->UpdateFolder(id, newName);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "POST") {
        // POST /api/folders/:id/moves
        if (id == "root") {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "cannot_move_to_root"}, {"path", "/api/folders/" + id + "/moves"}}.dump(), "application/json");
            return;
        }
        nlohmann::json body;
        try {
            body = nlohmann::json::parse(req.body);
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "invalid_json: " + std::string(e.what())}, {"path", "/api/folders/" + id + "/moves"}}.dump(), "application/json");
            return;
        }
        if (!body.contains("chatId")) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "missing_chatId"}, {"path", "/api/folders/" + id + "/moves"}}.dump(), "application/json");
            return;
        }
        std::string chatId = body.value("chatId", "");
        bool ok = store->MoveChat(chatId, id);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    res.status = 405;
    res.set_content(nlohmann::json{{"error", "method not allowed"}, {"path", req.path}}.dump(), "application/json");
}

} // namespace SHam::Server
