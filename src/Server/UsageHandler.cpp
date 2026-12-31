#include "UsageHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Systems/ChatStore.h"
#include "Core/Config.h"
#include "Core/SystemManager.h"

namespace SHam::Server {

void UsageHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    if (method != "GET") {
        res.status = 405;
        res.set_content(nlohmann::json{{"error", "method not allowed"}, {"path", req.path}}.dump(), "application/json");
        return;
    }

    auto* store = m_systems->Get<SHam::Systems::ChatStore>();
    auto* config = m_cfg;

    nlohmann::json out;
    out["chats_dir"] = config->Get<std::string>("storage.chats_dir", "data/chats");

    std::size_t folders_count = 0;
    std::size_t chats_count = 0;
    if (store) {
        folders_count = store->ListFolders("root").size();
        chats_count = store->List().size();
    }
    out["folders_count"] = folders_count;
    out["chats_count"] = chats_count;

    res.status = 200;
    res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
}

} // namespace SHam::Server
