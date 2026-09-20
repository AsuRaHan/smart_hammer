#include "Systems/Tools/GetTimeTool.h"

#include <ctime>
#include <iomanip>
#include <sstream>

#include <spdlog/spdlog.h>

namespace SHam::Systems {

std::string GetTimeTool::getName() const { return "get_time"; }

std::string GetTimeTool::getDescription() const {
    return "Возвращает текущее время сервера в формате ISO8601 (UTC). Аргументы не нужны.";
}

nlohmann::json GetTimeTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", nlohmann::json::object()},
        {"required", nlohmann::json::array()}
    };
}

std::string GetTimeTool::execute(const nlohmann::json& /*args*/) const {
    auto t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    std::ostringstream o;
    o << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
    return o.str();
}
}