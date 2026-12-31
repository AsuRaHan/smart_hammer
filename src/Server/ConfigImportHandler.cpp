#include "ConfigImportHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Core/Config.h"

namespace SHam::Server {

void ConfigImportHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    if (method != "POST") {
        res.status = 405;
        res.set_content(nlohmann::json{{"error", "method not allowed"}, {"path", req.path}}.dump(), "application/json");
        return;
    }

    nlohmann::json patch;
    try {
        patch = nlohmann::json::parse(req.body);
    } catch (const std::exception& e) {
        res.status = 400;
        res.set_content(nlohmann::json{{"error", "invalid_json: " + std::string(e.what())}}.dump(), "application/json");
        return;
    }

    if (!patch.is_object()) {
        res.status = 400;
        res.set_content(nlohmann::json{{"error", "patch_must_be_object"}}.dump(), "application/json");
        return;
    }

    m_cfg->MergePatch(patch);

    res.status = 200;
    res.set_content(nlohmann::json{{"ok", true}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
}

} // namespace SHam::Server
