#include "ToolsHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Systems/AgentSystem.h"
#include "Core/Config.h"
#include "Core/SystemManager.h"

namespace SHam::Server {

void ToolsHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    if (method != "POST") {
        res.status = 405;
        res.set_content(nlohmann::json{{"error", "method not allowed"}, {"path", req.path}}.dump(), "application/json");
        return;
    }

    auto* agent = m_systems->Get<SHam::Systems::AgentSystem>();
    if (!agent) {
        res.status = 500;
        res.set_content(nlohmann::json{{"error", "no_agent"}}.dump(), "application/json");
        return;
    }

    auto* engine = agent->Engine();
    if (!engine) {
        res.status = 500;
        res.set_content(nlohmann::json{{"error", "no_engine"}}.dump(), "application/json");
        return;
    }

    nlohmann::json body;
    try {
        body = nlohmann::json::parse(req.body);
    } catch (const std::exception& e) {
        res.status = 400;
        res.set_content(nlohmann::json{{"error", "invalid_json: " + std::string(e.what())}}.dump(), "application/json");
        return;
    }

    if (!body.is_object() || !body.contains("tool")) {
        res.status = 400;
        res.set_content(nlohmann::json{{"error", "missing_tool"}}.dump(), "application/json");
        return;
    }

    std::string tool = body.value("tool", "");
    bool isEnable = req.path.find("/enable") != std::string::npos;

    auto changed = isEnable ? engine->EnableTools({tool}) : engine->DisableTools({tool});

    nlohmann::json out;
    out["ok"] = true;
    out["tool"] = tool;
    out["changed"] = changed;
    res.status = 200;
    res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
}

} // namespace SHam::Server
