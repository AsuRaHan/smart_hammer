#include "WorkingDirectoryHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Core/System.h"
#include "Core/SystemManager.h"

namespace SHam::Server {

void WorkingDirectoryHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    if (method != "GET") {
        res.status = 405;
        res.set_content(nlohmann::json{{"error", "method not allowed"}, {"path", req.path}}.dump(), "application/json");
        return;
    }

    auto* wd = &m_systems->WorkingDir();
    if (!wd) {
        res.status = 500;
        res.set_content(nlohmann::json{{"error", "no_working_dir"}}.dump(), "application/json");
        return;
    }

    nlohmann::json out;
    out["path"] = wd->ToUtf8();
    res.status = 200;
    res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
}

} // namespace SHam::Server
