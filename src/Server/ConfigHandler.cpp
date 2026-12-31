#include "ConfigHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Core/Config.h"

namespace SHam::Server {

void ConfigHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    if (method == "GET") {
        nlohmann::json out;
        out["http"] = m_cfg->Raw()["http"];
        out["realtime"] = m_cfg->Raw()["realtime"];
        out["app"] = m_cfg->Raw()["app"];

        res.status = 200;
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    } else if (method == "POST") {
        nlohmann::json patch;
        try {
            patch = nlohmann::json::parse(req.body);
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "invalid_json: " + std::string(e.what())}}.dump(), "application/json");
            return;
        }

        m_cfg->MergePatch(patch);

        res.status = 200;
        res.set_content(nlohmann::json{{"ok", true}}.dump(), "application/json");
    } else {
        res.status = 405;
        res.set_content(nlohmann::json{{"error", "method not allowed"}}.dump(), "application/json");
    }
}

} // namespace SHam::Server
