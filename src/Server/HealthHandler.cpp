#include "HealthHandler.h"

#include "Systems/ChatUtils.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace SHam::Server {

void HealthHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    (void)method;
    (void)req;

    nlohmann::json j;
    j["status"]  = "ok";
    j["service"] = "SHam";
    j["time"]    = SHam::Systems::ChatUtils::NowIso();

    res.status = 200;
    res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
}

} // namespace SHam::Server
