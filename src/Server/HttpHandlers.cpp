#include "HttpHandlers.h"

#include "HttpRouter.h"
#include "HealthHandler.h"
#include "ConfigHandler.h"
#include "FolderHandler.h"
#include "ChatHandler.h"
#include "MemoryHandler.h"
#include "UsageHandler.h"
#include "ToolsHandler.h"
#include "WorkingDirectoryHandler.h"
#include "ConfigImportHandler.h"

#include "Systems/ChatStore.h"
#include "Systems/AgentSystem.h"
#include "Systems/MemorySystem.h"
#include "Systems/ChatUtils.h"
#include "Systems/ChatJson.h"

#include "Core/Config.h"
#include "Core/SystemManager.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <cstddef>
#include <cstdlib>
#include <system_error>

#include <memory>
#include <string>

namespace SHam::Server {

namespace {

nlohmann::json JsonError(int status, const std::string& error, const std::string& path = "") {
    nlohmann::json j;
    j["error"] = error;
    j["path"]  = path;
    return j;
}

void SendJson(httplib::Response& res, int status, const nlohmann::json& j) {
    res.status = status;
    res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
}

} // namespace

std::vector<std::shared_ptr<HttpHandler>> CreateHandlers(Core::SystemContext& ctx, HttpRouter& router)
{
    auto* store  = ctx.systems.Get<SHam::Systems::ChatStore>();
    auto* memory = ctx.systems.Get<SHam::Systems::MemorySystem>();
    (void)store;
    (void)memory;

    // --- GET /api/health ---
    auto health = std::make_shared<HealthHandler>(ctx);
    router.Get("/api/health", [health](const httplib::Request& req, httplib::Response& res) {
        health->Handle("GET", req, res);
    });

    // --- GET /api/config ---
    auto configGet = std::make_shared<ConfigHandler>(ctx);
    router.Get("/api/config", [configGet](const httplib::Request& req, httplib::Response& res) {
        configGet->Handle("GET", req, res);
    });

    // --- POST /api/config ---
    auto configPost = std::make_shared<ConfigHandler>(ctx);
    router.Post("/api/config", [configPost](const httplib::Request& req, httplib::Response& res) {
        configPost->Handle("POST", req, res);
    });

    // --- GET /api/folders ---
    auto folderList = std::make_shared<FolderHandler>(ctx);
    router.Get("/api/folders", [folderList](const httplib::Request& req, httplib::Response& res) {
        folderList->Handle("GET", req, res);
    });

    // --- POST /api/folders ---
    auto folderCreate = std::make_shared<FolderHandler>(ctx);
    router.Post("/api/folders", [folderCreate](const httplib::Request& req, httplib::Response& res) {
        folderCreate->Handle("POST", req, res);
    });

    // --- GET /api/folders/:id ---
    auto folderGet = std::make_shared<FolderHandler>(ctx);
    router.Get(R"(/api/folders/([^/]+))", [folderGet](const httplib::Request& req, httplib::Response& res) {
        folderGet->Handle("GET", req, res);
    });

    // --- DELETE /api/folders/:id ---
    auto folderDelete = std::make_shared<FolderHandler>(ctx);
    router.Delete(R"(/api/folders/([^/]+))", [folderDelete](const httplib::Request& req, httplib::Response& res) {
        folderDelete->Handle("DELETE", req, res);
    });

    // --- PATCH /api/folders/:id ---
    auto folderPatch = std::make_shared<FolderHandler>(ctx);
    router.Patch(R"(/api/folders/([^/]+))", [folderPatch](const httplib::Request& req, httplib::Response& res) {
        folderPatch->Handle("PATCH", req, res);
    });

    // --- POST /api/folders/:id/moves ---
    auto folderMove = std::make_shared<FolderHandler>(ctx);
    router.Post(R"(/api/folders/([^/]+)/moves)", [folderMove](const httplib::Request& req, httplib::Response& res) {
        folderMove->Handle("POST", req, res);
    });

    // --- GET /api/chats ---
    auto chatList = std::make_shared<ChatHandler>(ctx);
    router.Get("/api/chats", [chatList](const httplib::Request& req, httplib::Response& res) {
        chatList->Handle("GET", req, res);
    });

    // --- POST /api/chats ---
    auto chatCreate = std::make_shared<ChatHandler>(ctx);
    router.Post("/api/chats", [chatCreate](const httplib::Request& req, httplib::Response& res) {
        chatCreate->Handle("POST", req, res);
    });

    // --- GET /api/chats/:id ---
    auto chatGet = std::make_shared<ChatHandler>(ctx);
    router.Get(R"(/api/chats/([^/]+))", [chatGet](const httplib::Request& req, httplib::Response& res) {
        chatGet->Handle("GET", req, res);
    });

    // --- DELETE /api/chats/:id ---
    auto chatDelete = std::make_shared<ChatHandler>(ctx);
    router.Delete(R"(/api/chats/([^/]+))", [chatDelete](const httplib::Request& req, httplib::Response& res) {
        chatDelete->Handle("DELETE", req, res);
    });

    // --- GET /api/chats/:id/messages ---
    auto chatMessages = std::make_shared<ChatHandler>(ctx);
    router.Get(R"(/api/chats/([^/]+)/messages)", [chatMessages](const httplib::Request& req, httplib::Response& res) {
        chatMessages->Handle("GET", req, res);
    });

    // --- GET /api/chats/:id/recent ---
    auto chatRecent = std::make_shared<ChatHandler>(ctx);
    router.Get(R"(/api/chats/([^/]+)/recent)", [chatRecent](const httplib::Request& req, httplib::Response& res) {
        chatRecent->Handle("GET", req, res);
    });

    // --- GET /api/memory ---
    auto memoryGet = std::make_shared<MemoryHandler>(ctx);
    router.Get("/api/memory", [memoryGet](const httplib::Request& req, httplib::Response& res) {
        memoryGet->Handle("GET", req, res);
    });

    // --- POST /api/memory/search ---
    auto memorySearch = std::make_shared<MemoryHandler>(ctx);
    router.Post("/api/memory/search", [memorySearch](const httplib::Request& req, httplib::Response& res) {
        memorySearch->Handle("POST", req, res);
    });

    // --- GET /api/usage ---
    auto usage = std::make_shared<UsageHandler>(ctx);
    router.Get("/api/usage", [usage](const httplib::Request& req, httplib::Response& res) {
        usage->Handle("GET", req, res);
    });

    // --- POST /api/tools/enable ---
    auto toolsEnable = std::make_shared<ToolsHandler>(ctx);
    router.Post("/api/tools/enable", [toolsEnable](const httplib::Request& req, httplib::Response& res) {
        toolsEnable->Handle("POST", req, res);
    });

    // --- POST /api/tools/disable ---
    auto toolsDisable = std::make_shared<ToolsHandler>(ctx);
    router.Post("/api/tools/disable", [toolsDisable](const httplib::Request& req, httplib::Response& res) {
        toolsDisable->Handle("POST", req, res);
    });

    // --- GET /api/tools ---
    auto toolsGet = std::make_shared<ToolsHandler>(ctx);
    router.Get("/api/tools", [toolsGet](const httplib::Request& req, httplib::Response& res) {
        toolsGet->Handle("GET", req, res);
    });

    // --- GET /api/working-directory ---
    auto wd = std::make_shared<WorkingDirectoryHandler>(ctx);
    router.Get("/api/working-directory", [wd](const httplib::Request& req, httplib::Response& res) {
        wd->Handle("GET", req, res);
    });

    // --- POST /api/config/import ---
    auto configImport = std::make_shared<ConfigImportHandler>(ctx);
    router.Post("/api/config/import", [configImport](const httplib::Request& req, httplib::Response& res) {
        configImport->Handle("POST", req, res);
    });

    // --- GET /api/config/reset ---
    // Сбрасывает config.json в дефолты (ApplyDefaults + Save).
    auto configReset = std::make_shared<ConfigHandler>(ctx);
    router.Get("/api/config/reset", [configReset](const httplib::Request& req, httplib::Response& res) {
        if (!configReset->cfg()) { res.status = 500; res.set_content("{\"ok\":false,\"error\":\"no_config\"}", "application/json"); return; }
        configReset->cfg()->Reset();
        if (!configReset->cfg()->Save()) {
            spdlog::error("[Server] Config reset but Save() failed");
            res.status = 500;
            res.set_content("{\"ok\":false,\"error\":\"save_failed\"}", "application/json");
            return;
        }
        res.status = 200;
        res.set_content(nlohmann::json{{"ok", true}, {"success", true}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- GET /api/config/export ---
    // Выдаёт текущий config.json как скачиваемый JSON-файл (Content-Disposition: attachment).
    auto configExport = std::make_shared<ConfigHandler>(ctx);
    router.Get("/api/config/export", [configExport](const httplib::Request& req, httplib::Response& res) {
        if (!configExport->cfg()) { res.status = 500; res.set_content("{\"ok\":false,\"error\":\"no_config\"}", "application/json"); return; }
        nlohmann::json j = configExport->cfg()->Raw();
        res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        res.set_header("Content-Disposition", "attachment; filename=\"config.json\"");
    });

    return {health, configGet, configPost, folderList, folderCreate, folderGet, folderDelete, folderPatch, folderMove,
            chatList, chatCreate, chatGet, chatDelete, chatMessages, chatRecent,
            memoryGet, memorySearch, usage, toolsEnable, toolsDisable, toolsGet, wd, configImport, configReset, configExport};
}
} // namespace SHam::Server
